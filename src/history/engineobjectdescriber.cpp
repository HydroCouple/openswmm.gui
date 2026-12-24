/**
 * @file      engineobjectdescriber.cpp
 * @brief     What the change views ask about an object, answered from the open model's engine.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "history/engineobjectdescriber.h"

#include "core/unitsystem.h"
#include "ui/properties/xsectshapegeom.h"

#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_nodes.h>
#include <openswmm/engine/openswmm_spatial.h>
#include <openswmm/engine/openswmm_subcatchments.h>

#include <QCoreApplication>
#include <QSet>

#include <optional>
#include <vector>

namespace openswmmvis::history
{

namespace
{

QString tr(const char *text)
{
    return QCoreApplication::translate("EngineObjectDescriber", text);
}

int linkIndex(SWMM_Engine e, const QString &id)
{
    return e ? swmm_link_index(e, id.toUtf8().constData()) : -1;
}

int nodeIndex(SWMM_Engine e, const QString &id)
{
    return e ? swmm_node_index(e, id.toUtf8().constData()) : -1;
}

QString nodeId(SWMM_Engine e, int index)
{
    const char *id = swmm_node_id(e, index);
    return id ? QString::fromUtf8(id) : QString();
}

/// "CIRCULAR" for a link's cross-section; empty for a link without one.
QString shapeOf(SWMM_Engine e, int link)
{
    int shape = -1;
    if (swmm_link_get_xsect(e, link, &shape, nullptr, nullptr, nullptr, nullptr) != SWMM_OK)
        return {};
    return xsectShapeName(shape);
}

} // namespace

QString engineMapUnits(SWMM_Engine engine)
{
    char units[32] = {};
    if (!engine || swmm_spatial_get_map_units(engine, units, int(sizeof units)) != SWMM_OK)
        return {};
    const QString u = QString::fromUtf8(units).trimmed().toUpper();
    if (u == QLatin1String("FEET"))
        return QStringLiteral("ft");
    if (u == QLatin1String("METERS"))
        return QStringLiteral("m");
    return {};
}

int engineFlowUnits(SWMM_Engine engine)
{
    int units = 0;
    if (!engine || swmm_get_flow_units(engine, &units) != SWMM_OK)
        return 0;
    return units;
}

QStringList engineObjectIds(SWMM_Engine engine, const QString &kind)
{
    QStringList ids;
    if (!engine)
        return ids;
    const bool node = kind == QLatin1String("node");
    if (!node && kind != QLatin1String("link"))
        return ids;
    const int count = node ? swmm_node_count(engine) : swmm_link_count(engine);
    for (int i = 0; i < count; ++i) {
        const char *id = node ? swmm_node_id(engine, i) : swmm_link_id(engine, i);
        if (id)
            ids << QString::fromUtf8(id);
    }
    return ids;
}

ObjectDescriber engineObjectDescriber(std::function<SWMM_Engine()> engine)
{
    ObjectDescriber d;
    d.typeName = [engine](const QString &kind, const QString &id) -> QString {
        const SWMM_Engine e = engine();
        int type = -1;
        if (kind == QLatin1String("node")) {
            const int i = nodeIndex(e, id);
            if (i < 0 || swmm_node_get_type(e, i, &type) != SWMM_OK)
                return {};
            switch (type) {
            case SWMM_NODE_JUNCTION:
                return tr("Junction");
            case SWMM_NODE_OUTFALL:
                return tr("Outfall");
            case SWMM_NODE_STORAGE:
                return tr("Storage unit");
            case SWMM_NODE_DIVIDER:
                return tr("Divider");
            default:
                return {};
            }
        }
        if (kind == QLatin1String("link")) {
            const int i = linkIndex(e, id);
            if (i < 0 || swmm_link_get_type(e, i, &type) != SWMM_OK)
                return {};
            switch (type) {
            case SWMM_LINK_CONDUIT:
                return tr("Conduit");
            case SWMM_LINK_PUMP:
                return tr("Pump");
            case SWMM_LINK_ORIFICE:
                return tr("Orifice");
            case SWMM_LINK_WEIR:
                return tr("Weir");
            case SWMM_LINK_OUTLET:
                return tr("Outlet");
            default:
                return {};
            }
        }
        return {};
    };
    // "J9 to J4, 1.5 ft circular" for a conduit; "J9 to J4" for another link.
    d.summary = [engine](const QString &kind, const QString &id) -> QString {
        const SWMM_Engine e = engine();
        if (kind != QLatin1String("link"))
            return {};
        const int i = linkIndex(e, id);
        int from = -1, to = -1, type = -1;
        if (i < 0 || swmm_link_get_from_node(e, i, &from) != SWMM_OK ||
            swmm_link_get_to_node(e, i, &to) != SWMM_OK)
            return {};
        const QString ends = tr("%1 to %2").arg(nodeId(e, from), nodeId(e, to));
        int shape = -1;
        double size = 0.0;
        if (swmm_link_get_type(e, i, &type) != SWMM_OK || type != SWMM_LINK_CONDUIT ||
            swmm_link_get_xsect(e, i, &shape, &size, nullptr, nullptr, nullptr) != SWMM_OK)
            return ends;
        const QString shapeName = xsectShapeName(shape);
        const QString name = shapeName.toLower().replace(QLatin1Char('_'), QLatin1Char(' '));
        // These sections' first parameter is a transect, a street or a scale, not a size.
        if (shapeName == QLatin1String("IRREGULAR") || shapeName == QLatin1String("STREET") ||
            shapeName == QLatin1String("POLYGON"))
            return tr("%1, %2").arg(ends, name);
        UnitSystem units;
        units.setFlowUnits(swmm_FlowUnitsProperty(engineFlowUnits(e)));
        return tr("%1, %2 %3 %4")
            .arg(ends, QString::number(size, 'g', 6), units.lengthLabel(), name);
    };
    d.position = [engine](const QString &kind, const QString &id) -> std::optional<QPointF> {
        const SWMM_Engine e = engine();
        if (kind != QLatin1String("node"))
            return std::nullopt;
        const int i = nodeIndex(e, id);
        int present = 0;
        double x = 0.0, y = 0.0;
        if (i < 0 || swmm_spatial_node_has_coord(e, i, &present) != SWMM_OK || !present ||
            swmm_spatial_get_node_coord(e, i, &x, &y) != SWMM_OK)
            return std::nullopt;
        return QPointF(x, y);
    };
    d.geometry = [engine](const QString &kind, const QString &id) -> QPolygonF {
        const SWMM_Engine e = engine();
        const auto nodePoint = [e](int i) -> std::optional<QPointF> {
            int present = 0;
            double x = 0.0, y = 0.0;
            if (i < 0 || swmm_spatial_node_has_coord(e, i, &present) != SWMM_OK || !present ||
                swmm_spatial_get_node_coord(e, i, &x, &y) != SWMM_OK)
                return std::nullopt;
            return QPointF(x, y);
        };
        if (!e)
            return {};
        if (kind == QLatin1String("node")) {
            const std::optional<QPointF> at = nodePoint(nodeIndex(e, id));
            return at ? QPolygonF({*at}) : QPolygonF();
        }
        if (kind == QLatin1String("link")) {
            const int i = linkIndex(e, id);
            int from = -1, to = -1;
            if (i < 0 || swmm_link_get_from_node(e, i, &from) != SWMM_OK ||
                swmm_link_get_to_node(e, i, &to) != SWMM_OK)
                return {};
            const std::optional<QPointF> a = nodePoint(from), b = nodePoint(to);
            if (!a || !b)
                return {};
            // A GeoPackage model's vertices hold the link's two ends too: keep each point once.
            QPolygonF line{*a};
            const auto add = [&line](const QPointF &p) {
                if (line.last() != p)
                    line << p;
            };
            int count = 0;
            if (swmm_spatial_get_link_vertex_count(e, i, &count) == SWMM_OK && count > 0) {
                std::vector<double> x(static_cast<std::size_t>(count)),
                    y(static_cast<std::size_t>(count));
                if (swmm_spatial_get_link_vertices(e, i, x.data(), y.data(), count) == SWMM_OK)
                    for (int k = 0; k < count; ++k)
                        add(QPointF(x[std::size_t(k)], y[std::size_t(k)]));
            }
            add(*b);
            return line;
        }
        if (kind == QLatin1String("subcatchment")) {
            const int i = swmm_subcatch_index(e, id.toUtf8().constData());
            int count = 0;
            if (i < 0 || swmm_spatial_get_subcatch_polygon_count(e, i, &count) != SWMM_OK ||
                count <= 0)
                return {};
            std::vector<double> x(static_cast<std::size_t>(count)),
                y(static_cast<std::size_t>(count));
            if (swmm_spatial_get_subcatch_polygon(e, i, x.data(), y.data(), count) != SWMM_OK)
                return {};
            QPolygonF ring;
            for (int k = 0; k < count; ++k)
                ring << QPointF(x[std::size_t(k)], y[std::size_t(k)]);
            return ring;
        }
        return {};
    };
    d.linkShape = [engine](const QString &linkId) -> QString {
        const SWMM_Engine e = engine();
        const int i = linkIndex(e, linkId);
        return i < 0 ? QString() : shapeOf(e, i);
    };
    d.connected = [engine](const QString &kind, const QString &id) {
        QVector<QPair<QString, QString>> out;
        const SWMM_Engine e = engine();
        if (!e)
            return out;
        const auto ends = [e](int link, int *from, int *to) {
            return swmm_link_get_from_node(e, link, from) == SWMM_OK &&
                   swmm_link_get_to_node(e, link, to) == SWMM_OK;
        };
        QSet<int> nodes;
        if (kind == QLatin1String("node")) {
            if (const int i = nodeIndex(e, id); i >= 0)
                nodes.insert(i);
        } else if (kind == QLatin1String("link")) {
            int from = -1, to = -1;
            if (const int i = linkIndex(e, id); i >= 0 && ends(i, &from, &to))
                nodes << from << to;
        } else if (kind == QLatin1String("subcatchment")) {
            int outlet = -1;
            if (const int i = swmm_subcatch_index(e, id.toUtf8().constData());
                i >= 0 && swmm_subcatch_get_outlet(e, i, &outlet) == SWMM_OK && outlet >= 0)
                nodes.insert(outlet);
        }
        const auto add = [&out, &kind, &id](const QString &otherKind, const char *otherId) {
            const QString other = otherId ? QString::fromUtf8(otherId) : QString();
            if (!other.isEmpty() && !(otherKind == kind && other == id))
                out.push_back({otherKind, other});
        };
        for (int n : std::as_const(nodes))
            add(QStringLiteral("node"), swmm_node_id(e, n));
        for (int i = 0, count = swmm_link_count(e); i < count; ++i) {
            int from = -1, to = -1;
            if (ends(i, &from, &to) && (nodes.contains(from) || nodes.contains(to)))
                add(QStringLiteral("link"), swmm_link_id(e, i));
        }
        for (int i = 0, count = swmm_subcatch_count(e); i < count; ++i) {
            int outlet = -1;
            if (swmm_subcatch_get_outlet(e, i, &outlet) == SWMM_OK && nodes.contains(outlet))
                add(QStringLiteral("subcatchment"), swmm_subcatch_id(e, i));
        }
        return out;
    };
    return d;
}

QRectF NetworkSketch::extent() const
{
    QRectF r;
    const auto add = [&r](const QRectF &b) { r = r.isNull() ? b : r.united(b); };
    for (const QPolygonF &a : areas)
        add(a.boundingRect());
    for (const QPolygonF &l : lines)
        add(l.boundingRect());
    for (const QPointF &p : points)
        add(QRectF(p, QSizeF(0.0, 0.0)));
    return r;
}

NetworkSketch engineNetworkSketch(SWMM_Engine engine)
{
    NetworkSketch s;
    if (!engine)
        return s;
    const ObjectDescriber d = engineObjectDescriber([engine] { return engine; });
    const auto each = [&](int count, const char *(*idOf)(SWMM_Engine, int), const char *kind,
                          const std::function<void(const QPolygonF &)> &take) {
        for (int i = 0; i < count; ++i)
            if (const char *id = idOf(engine, i))
                if (const QPolygonF g = d.geometry(QLatin1String(kind), QString::fromUtf8(id));
                    !g.isEmpty())
                    take(g);
    };
    each(swmm_subcatch_count(engine), swmm_subcatch_id, "subcatchment",
         [&s](const QPolygonF &g) { s.areas << g; });
    each(swmm_link_count(engine), swmm_link_id, "link", [&s](const QPolygonF &g) { s.lines << g; });
    each(swmm_node_count(engine), swmm_node_id, "node",
         [&s](const QPolygonF &g) { s.points << g.first(); });
    return s;
}

} // namespace openswmmvis::history
