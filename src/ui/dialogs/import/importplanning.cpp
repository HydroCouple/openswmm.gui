/**
 * @file      importplanning.cpp
 * @brief     FEATURE_LAYER_TO_SWMM_IMPORT — the pure planning core.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/import/importplanning.h"
#include "ui/heatproperties.h"

#include <QCoreApplication>
#include <QHash>
#include <QLocale>
#include <QPair>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <limits>

namespace openswmmvis::import
{

namespace
{

const double kCoordEps = 1e-6; // model-unit coordinate comparison epsilon

/**
 * @param[in] s Required null-terminated source text, not retained.
 * @return Translation in ImportPlanning context, no source/planning state mutation.
 */
QString trPlan(const char *s)
{
    return QCoreApplication::translate("ImportPlanning", s);
}

/**
 * @param[in] a First model-CRS point.
 * @param[in] b Second model-CRS point, no CRS/unit conversion.
 * @return Both component absolute differences<=1e-6 model units, not Euclidean tolerance.
 *   NaN/infinity differences false. Pure comparison.
 */
bool numericallyEqual(const QPointF &a, const QPointF &b)
{
    return std::abs(a.x() - b.x()) <= kCoordEps && std::abs(a.y() - b.y()) <= kCoordEps;
}

/**
 * @param[in] a Ordered model-CRS vertex vector.
 * @param[in] b Comparison vector in same units/order.
 * @return Equal sizes and all corresponding points numericallyEqual; both empty true. No
 *   reversed-line/topology equivalence, cyclic normalization, mutation or unit conversion.
 */
bool polylinesEqual(const QVector<QPointF> &a, const QVector<QPointF> &b)
{
    if (a.size() != b.size())
        return false;
    for (int i = 0; i < a.size(); ++i)
        if (!numericallyEqual(a[i], b[i]))
            return false;
    return true;
}

/*! Parse a numeric out of a QVariant, accepting numeric strings in C
 *  or current locale.
 * @param[in] v Raw numeric/bool or text-convertible QVariant, no unit conversion.
 * @param[out] out Required nonnull destination on success; unchanged failed text parse. Numeric
 *   primitives assigned via toDouble without finite/precision check.
 * @return True recognized numeric/bool or trimmed nonempty text parsed C then current QLocale,
 *   false otherwise. Double nonfinite remains possible; integer coercer caller responsible
 *   representability. No source mutation.
 */
bool toDoubleLenient(const QVariant &v, double *out)
{
    switch (v.typeId()) {
    case QMetaType::Double:
    case QMetaType::Float:
    case QMetaType::Int:
    case QMetaType::UInt:
    case QMetaType::LongLong:
    case QMetaType::ULongLong:
    case QMetaType::Bool:
        *out = v.toDouble();
        return true;
    default:
        break;
    }
    const QString s = v.toString().trimmed();
    if (s.isEmpty())
        return false;
    bool ok = false;
    double d = QLocale::c().toDouble(s, &ok);
    if (!ok)
        d = QLocale().toDouble(s, &ok);
    if (ok)
        *out = d;
    return ok;
}

/*! The mapped cell a binding yields for one feature, before coercion.
 * @param[in] b Optional borrowed binding, null invalid.
 * @param[in] attrs Exact-key source field map.
 * @return The cell of b's source field when it is valid, non-null and not blank text; otherwise an
 *   invalid QVariant (no column, or a blank cell: the caller falls back). No coercion or mutation.
 */
QVariant cellValue(const AttributeBinding *b, const QVariantMap &attrs)
{
    if (!b || b->sourceField.isEmpty())
        return {};
    const QVariant cell = attrs.value(b->sourceField);
    if (cell.isValid() && !cell.isNull() &&
        !(cell.typeId() == QMetaType::QString && cell.toString().trimmed().isEmpty()))
        return cell;
    return {};
}

/*! Coerce one raw value for a row and check it.
 * @param[in] ta Target row: type, enum choices, heat range and reference kind.
 * @param[in] raw Cell or default value.
 * @param[in] snapshot Names of the project's curves and time series per reference kind.
 * @param[out] out The coerced value, or invalid when raw gives none (null, or empty text).
 * @param[out] err Reason when the value is rejected.
 * @return False when raw does not coerce, a heat value is out of range, or a reference names no
 *   object of its kind ("*" names the ideal pump).
 */
bool resolveValue(const TargetAttribute &ta, const QVariant &raw, const ModelSnapshot &snapshot,
                  QVariant *out, QString *err)
{
    *out = QVariant();
    bool ok = true;
    const QVariant v = coerceValue(raw, ta, &ok, err);
    if (!ok)
        return false;
    if (!v.isValid() || v.isNull() || (v.typeId() == QMetaType::QString && v.toString().isEmpty()))
        return true;
    const int heatAttr = OpenSWMMVis::heatPropertyIndex(ta.key);
    if (heatAttr >= 0 && !OpenSWMMVis::heatPropertyValueValid(heatAttr, v.toDouble())) {
        *err = trPlan("Heat property is outside its valid range: %1").arg(ta.label);
        return false;
    }
    if (ta.refKind >= 0) {
        const QString name = v.toString();
        const bool idealPump = ta.refKind == kRefPumpCurve && name == QLatin1String("*");
        if (!idealPump && !snapshot.refNames.value(ta.refKind).contains(name)) {
            *err = trPlan("no %1 named \"%2\" in the project").arg(ta.label, name);
            return false;
        }
    }
    *out = v;
    return true;
}

/*! Common-to-all-node-kinds attribute keys — the safe subset applied
 *  when an Update hits a type-mismatched node.
 * @param[in] key Exact target key, no normalization.
 * @return True only invertElev/tag, safe subset retained for type-mismatched node Update. No source
 *   query/write.
 */
bool isCommonNodeKey(const QString &key)
{
    return key == QLatin1String("invertElev") || key == QLatin1String("tag");
}

/*! Common-to-all-link-kinds attribute keys under type mismatch.
 * @param[in] key Exact target key, no normalization.
 * @return True only tag, retained for type-mismatched link Update. Does not authorize
 *   endpoint/geometry rewiring or source mutation.
 */
bool isCommonLinkKey(const QString &key)
{
    return key == QLatin1String("tag");
}

/*!
 * Uniform grid over the endpoint-snap candidates (snapshot nodes plus the junctions this run
 * will auto-create), so each link end inspects only the cells around it instead of every node.
 * The cell size is the snap tolerance. Gives the same answer as scanning every candidate: the
 * nearest one within the tolerance, ties broken by the smaller name. A tolerance that is not
 * a positive finite number, or a coordinate too large for a cell index, falls back to the
 * scan (such candidates live in an always-scanned list).
 */
class SnapIndex
{
public:
    /**
     * @param[in] tolerance Snap tolerance in model-CRS units; also the cell size.
     */
    explicit SnapIndex(double tolerance)
        : m_tol(tolerance), m_gridded(std::isfinite(tolerance) && tolerance > 0.0)
    {
    }

    /**
     * @param[in] name Candidate node name.
     * @param[in] pos Candidate position in model-CRS units.
     */
    void insert(const QString &name, const QPointF &pos)
    {
        CellKey key;
        if (cellOf(pos, &key))
            m_cells[key].append({name, pos});
        else
            m_loose.append({name, pos});
    }

    /**
     * @brief Forget a candidate inserted with the same name and position; no-op if absent.
     */
    void remove(const QString &name, const QPointF &pos)
    {
        CellKey key;
        QVector<Entry> &list = cellOf(pos, &key) ? m_cells[key] : m_loose;
        for (int i = 0; i < list.size(); ++i)
            if (list[i].name == name) {
                list.removeAt(i);
                return;
            }
    }

    /**
     * @param[in] pt Query point in model-CRS units.
     * @return Name of the nearest candidate whose squared distance is at most tolerance², ties
     *   by the smaller name; empty when none qualifies.
     */
    QString nearest(const QPointF &pt) const
    {
        double bestD2 = std::numeric_limits<double>::max();
        QString best;
        const auto consider = [&](const Entry &e) {
            const double dx = e.pos.x() - pt.x();
            const double dy = e.pos.y() - pt.y();
            const double d2 = dx * dx + dy * dy;
            if (d2 < bestD2 || (d2 == bestD2 && e.name < best)) {
                bestD2 = d2;
                best = e.name;
            }
        };
        for (const Entry &e : m_loose)
            consider(e);
        CellKey lo, hi;
        if (cellOf(pt - QPointF(m_tol, m_tol), &lo) && cellOf(pt + QPointF(m_tol, m_tol), &hi)) {
            // One extra ring absorbs rounding at the tolerance boundary.
            for (qint64 cx = lo.first - 1; cx <= hi.first + 1; ++cx)
                for (qint64 cy = lo.second - 1; cy <= hi.second + 1; ++cy) {
                    const auto it = m_cells.constFind(CellKey(cx, cy));
                    if (it != m_cells.constEnd())
                        for (const Entry &e : *it)
                            consider(e);
                }
        } else {
            for (const QVector<Entry> &list : m_cells)
                for (const Entry &e : list)
                    consider(e);
        }
        return (!best.isEmpty() && bestD2 <= m_tol * m_tol) ? best : QString();
    }

private:
    using CellKey = QPair<qint64, qint64>;
    struct Entry {
        QString name;
        QPointF pos;
    };

    /**
     * @return False when the index is not gridded or the cell index is not representable
     *   (NaN included); *key is then unchanged.
     */
    bool cellOf(const QPointF &p, CellKey *key) const
    {
        if (!m_gridded)
            return false;
        const double fx = std::floor(p.x() / m_tol);
        const double fy = std::floor(p.y() / m_tol);
        if (!(std::abs(fx) < 1e15 && std::abs(fy) < 1e15))
            return false;
        *key = CellKey(static_cast<qint64>(fx), static_cast<qint64>(fy));
        return true;
    }

    double m_tol = 0.0;
    bool m_gridded = false;
    QHash<CellKey, QVector<Entry>> m_cells;
    QVector<Entry> m_loose;
};

struct EndpointResolution {
    bool ok = false;
    QString nodeName;
    bool autoCreated = false;
    QString failReason;
};

} // namespace

// ---------------------------------------------------------------------------
// coerceValue
// ---------------------------------------------------------------------------

QVariant coerceValue(const QVariant &raw, const TargetAttribute &attr, bool *ok, QString *errorOut)
{
    *ok = true;
    if (!raw.isValid() || raw.isNull())
        return {}; // "not provided" — caller leaves the engine default

    // Enum-typed: integer code or case-insensitive label.
    if (!attr.enumChoices.isEmpty()) {
        double d = 0.0;
        if (toDoubleLenient(raw, &d) && std::abs(d - std::round(d)) < 1e-9) {
            const int code = static_cast<int>(std::llround(d));
            for (const EnumChoice &c : attr.enumChoices)
                if (c.code == code)
                    return QVariant(code);
        }
        const QString s = raw.toString().trimmed();
        for (const EnumChoice &c : attr.enumChoices)
            if (QString::compare(s, c.label, Qt::CaseInsensitive) == 0)
                return QVariant(c.code);
        *ok = false;
        if (errorOut)
            *errorOut =
                trPlan("\"%1\" is not a valid value for %2").arg(raw.toString(), attr.label);
        return {};
    }

    switch (attr.type) {
    case QMetaType::Double: {
        double d = 0.0;
        if (toDoubleLenient(raw, &d))
            return QVariant(d);
        *ok = false;
        if (errorOut)
            *errorOut = trPlan("\"%1\" is not a number for %2").arg(raw.toString(), attr.label);
        return {};
    }
    case QMetaType::Int: {
        double d = 0.0;
        if (toDoubleLenient(raw, &d) && std::abs(d - std::round(d)) < 1e-9)
            return QVariant(static_cast<int>(std::llround(d)));
        *ok = false;
        if (errorOut)
            *errorOut = trPlan("\"%1\" is not an integer for %2").arg(raw.toString(), attr.label);
        return {};
    }
    case QMetaType::QString:
    default:
        return QVariant(raw.toString().trimmed());
    }
}

// ---------------------------------------------------------------------------
// buildImportPlan
// ---------------------------------------------------------------------------

ImportPlan buildImportPlan(const ImportMapping &mapping, const ModelSnapshot &snapshot,
                           const QVector<SourceFeature> &features)
{
    ImportPlan plan;
    plan.items.reserve(features.size());

    const TargetKind kind = mapping.kind;
    const bool linkKind = ImportTargetRegistry::isLinkKind(kind);
    const bool gageKind = (kind == TargetKind::RainGage);
    const QVector<TargetAttribute> attrs = ImportTargetRegistry::attributesFor(kind);

    const AttributeBinding *nameBinding = mapping.binding(QStringLiteral("name"));
    const bool nameBound = nameBinding && !nameBinding->sourceField.isEmpty();

    const AttributeBinding *fromBinding = mapping.binding(QStringLiteral("fromNode"));
    const AttributeBinding *toBinding = mapping.binding(QStringLiteral("toNode"));

    QSet<QString> seenNames;              // duplicate-in-source guard
    QHash<QString, QPointF> pendingNodes; // nodes this run will create
    int autoCounter = 1;

    // Only link runs snap endpoints; the index holds every snapshot node and every pending one.
    const bool snapping = linkKind && mapping.endpointsSnap;
    SnapIndex snapIndex(mapping.snapToleranceMapUnits);
    if (snapping)
        for (auto it = snapshot.nodes.constBegin(); it != snapshot.nodes.constEnd(); ++it)
            snapIndex.insert(it.key(), it.value());
    const auto addPending = [&](const QString &n, const QPointF &p) {
        pendingNodes.insert(n, p);
        if (snapping)
            snapIndex.insert(n, p);
    };
    const auto dropPending = [&](const QString &n) {
        const auto it = pendingNodes.constFind(n);
        if (it == pendingNodes.constEnd())
            return;
        if (snapping)
            snapIndex.remove(n, it.value());
        pendingNodes.erase(it);
    };

    // When the target itself is a node kind, features planned for
    // creation also become snappable/referable endpoints for any
    // *later* link import run — but within THIS run only link kinds
    // need pendingNodes, fed by auto-created junctions.

    auto nodeExists = [&](const QString &n) {
        return snapshot.nodes.contains(n) || pendingNodes.contains(n);
    };
    auto nodePos = [&](const QString &n) -> QPointF {
        if (snapshot.nodes.contains(n))
            return snapshot.nodes.value(n);
        return pendingNodes.value(n);
    };

    auto nextAutoName = [&]() -> QString {
        QString n;
        do {
            n = mapping.autoNodePrefix + QString::number(autoCounter++);
        } while (nodeExists(n) || seenNames.contains(n));
        return n;
    };

    auto resolveEndpoint = [&](const AttributeBinding *fieldBinding, const QVariantMap &featAttrs,
                               const QPointF &pt) -> EndpointResolution {
        EndpointResolution r;
        QStringList tried;

        // 1) attribute columns
        if (mapping.endpointsFromFields && fieldBinding && !fieldBinding->sourceField.isEmpty()) {
            const QString ref = featAttrs.value(fieldBinding->sourceField).toString().trimmed();
            if (!ref.isEmpty()) {
                if (nodeExists(ref)) {
                    r.ok = true;
                    r.nodeName = ref;
                    return r;
                }
                tried << trPlan("column node \"%1\" not found").arg(ref);
            } else {
                tried << trPlan("endpoint column empty");
            }
        }

        // 2) spatial snap
        if (mapping.endpointsSnap) {
            const QString best = snapIndex.nearest(pt);
            if (!best.isEmpty()) {
                r.ok = true;
                r.nodeName = best;
                return r;
            }
            tried << trPlan("no node within snap tolerance");
        }

        // 3) auto-create junction
        if (mapping.autoCreateJunctions) {
            r.ok = true;
            r.autoCreated = true;
            r.nodeName = nextAutoName();
            addPending(r.nodeName, pt);
            return r;
        }

        r.failReason = tried.isEmpty() ? trPlan("no endpoint-resolution strategy enabled")
                                       : tried.join(QStringLiteral("; "));
        return r;
    };

    // Defaults are the same for every feature: coerce them once. A default that does not coerce
    // fails only the items that fall back to it.
    QVariantMap defaultValues;
    QHash<QString, QString> defaultErrors;
    QString lengthKey; // the conduit length row when its binding derives it
    for (const TargetAttribute &ta : attrs) {
        if (ta.adapterProperty.isEmpty())
            continue; // ctor-consumed
        const AttributeBinding *b = mapping.binding(ta.key);
        if (!b)
            continue;
        if (b->derive && ta.derive == Derivation::GeometryLength && linkKind)
            lengthKey = ta.key;
        if (!b->defaultValue.isValid() || b->defaultValue.isNull())
            continue;
        QVariant v;
        QString err;
        if (!resolveValue(ta, b->defaultValue, snapshot, &v, &err))
            defaultErrors.insert(ta.key, err);
        else if (v.isValid())
            defaultValues.insert(ta.key, v);
    }

    // The link's drawn polyline runs from the from-node through the interior vertices to the
    // to-node, which is what the model layer measures.
    const auto linkLength = [&](const QString &from, const QVector<QPointF> &interior,
                                const QString &to) {
        QVector<QPointF> line;
        line.reserve(interior.size() + 2);
        line << nodePos(from) << interior << nodePos(to);
        return openswmmvis::geometry::polylineLengthModelUnits(line, snapshot.lengthFrame);
    };

    // Drop the rows whose whenKey condition the object's values rule out.
    const auto dropInapplicable = [&](QVariantMap &values) {
        for (const TargetAttribute &ta : attrs)
            if (!ta.whenKey.isEmpty() && values.contains(ta.key) &&
                !ImportTargetRegistry::applies(ta, values))
                values.remove(ta.key);
    };

    for (const SourceFeature &f : features) {
        PlannedItem item;
        item.fid = f.fid;

        auto fail = [&](const QString &msg) {
            item.action = PlannedItem::Action::Error;
            item.messages << msg;
        };

        // ---- name -----------------------------------------------------
        if (!nameBound) {
            fail(trPlan("no source column mapped for the unique identifier"));
            plan.items.append(item);
            continue;
        }
        item.name = f.attrs.value(nameBinding->sourceField).toString().trimmed();
        if (item.name.isEmpty()) {
            fail(trPlan("empty unique identifier"));
            plan.items.append(item);
            continue;
        }
        if (seenNames.contains(item.name)) {
            fail(trPlan("duplicate identifier \"%1\" in source layer").arg(item.name));
            plan.items.append(item);
            continue;
        }

        // ---- geometry -------------------------------------------------
        if (!f.geometryOk) {
            fail(f.geometryError.isEmpty() ? trPlan("unusable geometry") : f.geometryError);
            plan.items.append(item);
            continue;
        }
        if (!linkKind) {
            if (f.points.isEmpty()) {
                fail(trPlan("feature has no point geometry"));
                plan.items.append(item);
                continue;
            }
            item.x = f.points.first().x();
            item.y = f.points.first().y();
        } else {
            if (f.points.size() < 2) {
                fail(trPlan("polyline needs at least 2 vertices"));
                plan.items.append(item);
                continue;
            }
            item.interiorVertices = f.points.mid(1, f.points.size() - 2);
        }

        // ---- mapped cells (adapter-backed keys only) ------------------
        // Every item coerces its non-blank cells, so bad source data fails even a Skip.
        bool attrError = false;
        QVariantMap columnValues;
        for (const TargetAttribute &ta : attrs) {
            if (ta.adapterProperty.isEmpty())
                continue; // ctor-consumed
            const QVariant raw = cellValue(mapping.binding(ta.key), f.attrs);
            if (!raw.isValid())
                continue;
            QVariant v;
            QString err;
            if (!resolveValue(ta, raw, snapshot, &v, &err)) {
                fail(err);
                attrError = true;
                break;
            }
            if (v.isValid())
                columnValues.insert(ta.key, v);
        }
        if (attrError) {
            plan.items.append(item);
            continue;
        }

        // ---- conflict detection ---------------------------------------
        bool exists = false;
        bool typeMismatch = false;
        if (linkKind) {
            exists = snapshot.linkTypes.contains(item.name);
            typeMismatch = exists && snapshot.linkTypes.value(item.name) !=
                                         ImportTargetRegistry::swmmLinkType(kind);
        } else if (gageKind) {
            exists = snapshot.gages.contains(item.name);
        } else {
            exists = snapshot.nodes.contains(item.name);
            typeMismatch = exists && snapshot.nodeTypes.value(item.name) !=
                                         ImportTargetRegistry::swmmNodeType(kind);
        }

        if (exists) {
            if (mapping.conflict == ImportMapping::Conflict::Skip) {
                item.action = PlannedItem::Action::Skip;
                item.messages << trPlan("already exists — skipped");
                seenNames.insert(item.name);
                plan.items.append(item);
                continue;
            }

            // Update path: mapped cells only, never defaults ------------
            item.action = PlannedItem::Action::Update;
            item.attributeValues = columnValues;

            if (typeMismatch) {
                item.messages << trPlan("type differs from existing object — only common "
                                        "attributes applied (use \"Convert To\" to change type)");
                QVariantMap common;
                for (auto it = item.attributeValues.constBegin();
                     it != item.attributeValues.constEnd(); ++it) {
                    const bool keep =
                        linkKind ? isCommonLinkKey(it.key()) : isCommonNodeKey(it.key());
                    if (keep)
                        common.insert(it.key(), it.value());
                }
                item.attributeValues = common;
            }
            if (!mapping.updateAttributes)
                item.attributeValues.clear();

            if (mapping.updateGeometry) {
                if (linkKind) {
                    const auto lg = snapshot.linkGeoms.value(item.name);
                    item.geometryDiffers = !polylinesEqual(lg.interior, item.interiorVertices);
                } else if (gageKind) {
                    // No applyGageMove in the layer API today — gage
                    // position updates are deferred; surface the fact.
                    if (!numericallyEqual(snapshot.gages.value(item.name), QPointF(item.x, item.y)))
                        item.messages << trPlan("gage position differs — position updates for "
                                                "rain gages are not supported yet");
                } else {
                    item.geometryDiffers =
                        !numericallyEqual(snapshot.nodes.value(item.name), QPointF(item.x, item.y));
                }
                if (item.geometryDiffers)
                    item.messages << trPlan("geometry will be updated");
            }
            if (!lengthKey.isEmpty() && item.geometryDiffers && !typeMismatch &&
                mapping.updateAttributes && !item.attributeValues.contains(lengthKey)) {
                const auto lg = snapshot.linkGeoms.value(item.name);
                item.attributeValues.insert(lengthKey,
                                            linkLength(lg.from, item.interiorVertices, lg.to));
            }
            dropInapplicable(item.attributeValues);

            // Endpoints are never rewired on update; surface the fact
            // when column-resolved endpoints disagree with the model.
            if (linkKind && mapping.endpointsFromFields) {
                const auto lg = snapshot.linkGeoms.value(item.name);
                const QString wantFrom =
                    fromBinding ? f.attrs.value(fromBinding->sourceField).toString().trimmed()
                                : QString();
                const QString wantTo =
                    toBinding ? f.attrs.value(toBinding->sourceField).toString().trimmed()
                              : QString();
                if ((!wantFrom.isEmpty() && wantFrom != lg.from) ||
                    (!wantTo.isEmpty() && wantTo != lg.to)) {
                    item.endpointsDiffer = true;
                    item.messages << trPlan("source endpoints differ from existing link — "
                                            "endpoints are not rewired by import");
                }
            }

            if (item.attributeValues.isEmpty() && !item.geometryDiffers) {
                item.action = PlannedItem::Action::Skip;
                item.messages.prepend(trPlan("no changes to apply"));
            }
            seenNames.insert(item.name);
            plan.items.append(item);
            continue;
        }

        // ---- create path: values -------------------------------------
        // Column, else derived, else default; then conditions and required rows.
        QVariantMap values = columnValues;
        QString valueError;
        for (const TargetAttribute &ta : attrs) {
            if (ta.adapterProperty.isEmpty() || values.contains(ta.key) || ta.key == lengthKey)
                continue;
            const AttributeBinding *b = mapping.binding(ta.key);
            if (!b)
                continue;
            if (b->derive && ImportTargetRegistry::isTerrainDerivation(ta.derive))
                item.terrainKeys << ta.key;
            if (const auto e = defaultErrors.constFind(ta.key); e != defaultErrors.constEnd()) {
                valueError = e.value();
                break;
            }
            if (const auto d = defaultValues.constFind(ta.key); d != defaultValues.constEnd())
                values.insert(ta.key, d.value());
        }
        if (valueError.isEmpty()) {
            dropInapplicable(values);
            for (const TargetAttribute &ta : attrs) {
                if (!ta.required || ta.adapterProperty.isEmpty() || values.contains(ta.key) ||
                    ta.key == lengthKey || item.terrainKeys.contains(ta.key) ||
                    !ImportTargetRegistry::applies(ta, values))
                    continue;
                if (ta.refKind == kRefPumpCurve)
                    continue; // no curve = the ideal pump
                if (ta.refKind >= 0) {
                    item.messages
                        << trPlan("no %1 set — assign one before running the model").arg(ta.label);
                    continue;
                }
                valueError = trPlan("required attribute \"%1\" has no value").arg(ta.label);
                break;
            }
        }
        if (!valueError.isEmpty()) {
            item.terrainKeys.clear();
            fail(valueError);
            plan.items.append(item);
            continue;
        }

        // ---- create path: geometry ------------------------------------
        if (linkKind) {
            const EndpointResolution fromR =
                resolveEndpoint(fromBinding, f.attrs, f.points.first());
            if (!fromR.ok) {
                fail(trPlan("upstream endpoint unresolved: %1").arg(fromR.failReason));
                plan.items.append(item);
                continue;
            }
            const EndpointResolution toR = resolveEndpoint(toBinding, f.attrs, f.points.last());
            if (!toR.ok) {
                // Roll back an auto-node created for the from-endpoint so
                // a failed feature leaves no side effects.
                if (fromR.autoCreated)
                    dropPending(fromR.nodeName);
                fail(trPlan("downstream endpoint unresolved: %1").arg(toR.failReason));
                plan.items.append(item);
                continue;
            }
            if (fromR.nodeName == toR.nodeName) {
                if (fromR.autoCreated)
                    dropPending(fromR.nodeName);
                if (toR.autoCreated)
                    dropPending(toR.nodeName);
                fail(trPlan("both endpoints resolve to node \"%1\"").arg(fromR.nodeName));
                plan.items.append(item);
                continue;
            }
            item.fromNode = fromR.nodeName;
            item.toNode = toR.nodeName;
            if (fromR.autoCreated) {
                item.autoNodeNames << fromR.nodeName;
                item.autoNodePos << f.points.first();
                item.messages << trPlan("junction \"%1\" will be created "
                                        "at the upstream end")
                                     .arg(fromR.nodeName);
            }
            if (toR.autoCreated) {
                item.autoNodeNames << toR.nodeName;
                item.autoNodePos << f.points.last();
                item.messages << trPlan("junction \"%1\" will be created "
                                        "at the downstream end")
                                     .arg(toR.nodeName);
            }
        } else if (ImportTargetRegistry::isNodeKind(kind)) {
            // A created node becomes referable by later features in the
            // same run (e.g. a subsequent link import is a separate run,
            // but consistency costs nothing).
            addPending(item.name, QPointF(item.x, item.y));
        }

        if (!lengthKey.isEmpty() && !values.contains(lengthKey))
            values.insert(lengthKey, linkLength(item.fromNode, item.interiorVertices, item.toNode));
        item.attributeValues = values;
        item.action = PlannedItem::Action::Create;
        seenNames.insert(item.name);
        plan.items.append(item);
    }

    plan.recount();
    return plan;
}

// ---------------------------------------------------------------------------
// applyTerrainDerivations
// ---------------------------------------------------------------------------

void applyTerrainDerivations(ImportPlan &plan, TargetKind kind, const ModelSnapshot &snapshot,
                             const TerrainSampler &sample, const TerrainParams &params)
{
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const QString invertKey = QStringLiteral("invertElev");
    const QString maxDepthKey = QStringLiteral("maxDepth");
    const QString offsetUpKey = QStringLiteral("offsetUp");
    const QString offsetDnKey = QStringLiteral("offsetDn");

    QHash<QString, QString> labels;
    for (const TargetAttribute &ta : ImportTargetRegistry::attributesFor(kind))
        labels.insert(ta.key, ta.label);

    // Scaled terrain value (model elevation units) at a point, if the terrain has one.
    const auto ground = [&](const QPointF &p) -> std::optional<double> {
        if (!sample)
            return std::nullopt;
        const std::optional<double> z = sample(p);
        if (!z || !std::isfinite(*z))
            return std::nullopt;
        return *z * params.vertFactor;
    };
    const QString why = sample ? trPlan("terrain \"%1\" has no value here").arg(params.terrainName)
                               : trPlan("no terrain is active");
    const auto fallBack = [&](PlannedItem &item, const QString &key) {
        item.messages << (item.attributeValues.contains(key)
                              ? trPlan("%1: %2 — the default value is used")
                              : trPlan("%1: %2 — the creation default is used"))
                             .arg(labels.value(key), why);
    };

    // Junctions the plan auto-creates, in plan order: position and invert (NaN = none).
    QHash<QString, QPointF> autoPos;
    QHash<QString, double> autoInvert;

    for (PlannedItem &item : plan.items) {
        if (item.action != PlannedItem::Action::Create)
            continue;

        if (!item.autoNodeNames.isEmpty()) {
            const int n = item.autoNodeNames.size();
            if (sample) {
                item.autoNodeInverts = QVector<double>(n, nan);
                item.autoNodeMaxDepths = QVector<double>(n, nan);
            }
            for (int i = 0; i < n && i < item.autoNodePos.size(); ++i) {
                double invert = nan;
                if (const std::optional<double> g = ground(item.autoNodePos[i])) {
                    invert = *g + params.nodeOffset;
                    item.autoNodeInverts[i] = invert;
                    item.autoNodeMaxDepths[i] = std::max(0.0, *g - invert);
                }
                autoPos.insert(item.autoNodeNames[i], item.autoNodePos[i]);
                autoInvert.insert(item.autoNodeNames[i], invert);
            }
        }
        if (item.terrainKeys.isEmpty())
            continue;

        if (ImportTargetRegistry::isLinkKind(kind)) {
            const auto deriveEnd = [&](const QString &key, const QString &node) {
                if (!item.terrainKeys.contains(key))
                    return;
                QPointF pos;
                double invert = 0.0;
                if (snapshot.nodes.contains(node)) {
                    pos = snapshot.nodes.value(node);
                    invert = snapshot.nodeInverts.value(node, 0.0);
                } else {
                    pos = autoPos.value(node);
                    const double a = autoInvert.value(node, nan);
                    invert = std::isfinite(a) ? a : 0.0;
                }
                if (const std::optional<double> g = ground(pos)) {
                    // The value goes through the mode-aware link adapter, so in ELEVATION mode
                    // it is an elevation (plan O4).
                    const double depth = std::max(0.0, *g + params.linkOffset - invert);
                    item.attributeValues.insert(key,
                                                snapshot.elevationOffsets ? invert + depth : depth);
                } else
                    fallBack(item, key);
            };
            deriveEnd(offsetUpKey, item.fromNode);
            deriveEnd(offsetDnKey, item.toNode);
            continue;
        }

        const std::optional<double> g = ground(QPointF(item.x, item.y));
        if (item.terrainKeys.contains(invertKey)) {
            if (g)
                item.attributeValues.insert(invertKey, *g + params.nodeOffset);
            else
                fallBack(item, invertKey);
        }
        if (item.terrainKeys.contains(maxDepthKey)) {
            if (g)
                item.attributeValues.insert(
                    maxDepthKey,
                    std::max(0.0, *g - item.attributeValues.value(invertKey, 0.0).toDouble()));
            else
                fallBack(item, maxDepthKey);
        }
    }
}

} // namespace openswmmvis::import
