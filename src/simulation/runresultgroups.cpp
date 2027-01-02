/**
 * @file      runresultgroups.cpp
 * @brief     The optional result groups a run can keep, as a loaded model has them.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "simulation/runresultgroups.h"

#include <openswmm/engine/openswmm_controls.h>
#include <openswmm/engine/openswmm_infrastructure.h>
#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_model.h>
#include <openswmm/engine/openswmm_nodes.h>
#include <openswmm/engine/openswmm_subcatchments.h>

#include <QCoreApplication>
#include <QDateTime>
#include <QLocale>
#include <QRegularExpression>
#include <QSet>
#include <QTimeZone>

namespace openswmmvis::simulation
{

namespace
{

QString tr(const char *text)
{
    return QCoreApplication::translate("RunResultGroups", text);
}

QString option(SWMM_Engine engine, const char *key)
{
    QByteArray text(1 << 20, '\0');
    if (swmm_options_get(engine, key, text.data(), int(text.size())) != SWMM_OK)
        return {};
    return QString::fromUtf8(text.constData()).trimmed();
}

/// The objects of one kind the model reports: only those have results.
QSet<int> reported(SWMM_Engine engine, const char *key, int count,
                   int (*indexOf)(SWMM_Engine, const char *))
{
    const QString asked = option(engine, key);
    QSet<int> out;
    if (asked == QLatin1String("ALL")) {
        for (int i = 0; i < count; ++i)
            out.insert(i);
    } else if (asked != QLatin1String("NONE")) {
        for (const QString &name : asked.split(QLatin1Char(','), Qt::SkipEmptyParts))
            if (const int i = indexOf(engine, name.toUtf8().constData()); i >= 0)
                out.insert(i);
    }
    return out;
}

/// The conduits the control rules act on: "CONDUIT C1 STATUS = OPEN" after THEN, ELSE or an AND
/// that follows them. Every other link counts as controlled anyway.
QSet<int> ruledConduits(SWMM_Engine engine)
{
    static const QRegularExpression action(
        QStringLiteral("^\\s*(?:THEN|ELSE|AND)\\s+(?:LINK|CONDUIT)\\s+(\\S+)"),
        QRegularExpression::MultilineOption | QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression then(QStringLiteral("^\\s*THEN\\b"),
                                         QRegularExpression::MultilineOption |
                                             QRegularExpression::CaseInsensitiveOption);
    QSet<int> out;
    QByteArray text(1 << 16, '\0');
    for (int r = 0; r < swmm_control_count(engine); ++r) {
        if (swmm_control_get_rule(engine, r, text.data(), int(text.size())) != SWMM_OK)
            continue;
        const QString rule = QString::fromUtf8(text.constData());
        const qsizetype from = rule.indexOf(then);
        if (from < 0)
            continue;
        for (auto it = action.globalMatch(rule, from); it.hasNext();)
            if (const int i = swmm_link_index(engine, it.next().captured(1).toUtf8().constData());
                i >= 0)
                out.insert(i);
    }
    return out;
}

} // namespace

QVector<RunResultGroup> runResultGroups(SWMM_Engine engine)
{
    if (!engine)
        return {};
    const int nodeCount = swmm_node_count(engine), linkCount = swmm_link_count(engine);
    const int subcatchCount = swmm_subcatch_count(engine);
    const QSet<int> nodes = reported(engine, "RPT_NODES", nodeCount, swmm_node_index);
    const QSet<int> links = reported(engine, "RPT_LINKS", linkCount, swmm_link_index);
    const QSet<int> subcatches =
        reported(engine, "RPT_SUBCATCHMENTS", subcatchCount, swmm_subcatch_index);

    int storages = 0, reportedStorages = 0;
    for (int i = 0; i < nodeCount; ++i) {
        int type = 0;
        if (swmm_node_get_type(engine, i, &type) == SWMM_OK && type == SWMM_NODE_STORAGE) {
            ++storages;
            reportedStorages += nodes.contains(i);
        }
    }
    const QSet<int> ruled = ruledConduits(engine);
    int conduits = 0, reportedConduits = 0, controlled = 0, reportedControlled = 0;
    for (int i = 0; i < linkCount; ++i) {
        int type = 0;
        if (swmm_link_get_type(engine, i, &type) != SWMM_OK)
            continue;
        const bool conduit = type == SWMM_LINK_CONDUIT;
        conduits += conduit;
        reportedConduits += conduit && links.contains(i);
        if (!conduit || ruled.contains(i)) {
            ++controlled;
            reportedControlled += links.contains(i);
        }
    }
    const int lids = qMax(0, swmm_lid_usage_count(engine));
    int reportedLids = 0;
    for (int i = 0; i < lids; ++i) {
        int subcatch = -1;
        reportedLids += swmm_lid_usage_get(engine, i, &subcatch, nullptr, nullptr, nullptr, nullptr,
                                           nullptr, nullptr, nullptr, nullptr) == SWMM_OK &&
                        subcatches.contains(subcatch);
    }
    const int inlets = qMax(0, swmm_inlet_usage_count(engine));
    int reportedInlets = 0;
    for (int i = 0; i < inlets; ++i) {
        SWMM_InletUsage usage{};
        reportedInlets +=
            swmm_inlet_usage_get(engine, i, &usage) == SWMM_OK &&
            (usage.host_kind == SWMM_INLET_HOST_LINK ? links : nodes).contains(usage.host_idx);
    }

    const QString routing = option(engine, "FLOW_ROUTING").toUpper();
    const bool regime = routing == QLatin1String("DYNWAVE") || routing == QLatin1String("FV");

    QVector<RunResultGroup> out;
    const auto add = [&out](const char *family, const QString &name, int count, int kept,
                            int variables, const QString &one, const QString &many) {
        RunResultGroup g{QLatin1String(family), name, {}, qint64(kept) * variables};
        g.objects = count == 0 ? tr("None in this model")
                    : kept == 0
                        ? tr("None reported")
                        : QLocale().toString(kept) + QLatin1Char(' ') + (kept == 1 ? one : many);
        out.push_back(g);
    };
    add("INFLOWS", tr("Inflow parts"), nodeCount, int(nodes.size()), 7, tr("node"), tr("nodes"));
    add("NODEBALANCE", tr("Outflow and losses"), nodeCount, int(nodes.size()), 2, tr("node"),
        tr("nodes"));
    add("STORAGE", tr("Storage"), storages, reportedStorages, 3, tr("storage node"),
        tr("storage nodes"));
    add("SETTINGS", tr("Control"), controlled, reportedControlled, 2, tr("controlled link"),
        tr("controlled links"));
    add("REGIME", tr("Flow regime"), conduits, regime ? reportedConduits : 0, 2, tr("conduit"),
        tr("conduits"));
    if (!regime && conduits > 0)
        out.back().objects = tr("Not with this flow routing");
    add("LINKLOSSES", tr("Conduit losses"), conduits, reportedConduits, 2, tr("conduit"),
        tr("conduits"));
    add("LID", tr("LID units"), lids, reportedLids, 12, tr("unit"), tr("units"));
    add("INLETS", tr("Street inlets"), inlets, reportedInlets, 4, tr("inlet"), tr("inlets"));
    add("SURFACE", tr("Surface"), subcatchCount, int(subcatches.size()), 2, tr("subcatchment"),
        tr("subcatchments"));
    return out;
}

qint64 runReportSteps(SWMM_Engine engine)
{
    if (!engine)
        return 0;
    const auto at = [engine](const char *date, const char *time) {
        return QDateTime(QDate::fromString(option(engine, date), QStringLiteral("MM/dd/yyyy")),
                         QTime::fromString(option(engine, time), QStringLiteral("HH:mm:ss")),
                         QTimeZone::UTC);
    };
    const QDateTime start = at("START_DATE", "START_TIME");
    const QDateTime report = at("REPORT_START_DATE", "REPORT_START_TIME");
    const QDateTime end = at("END_DATE", "END_TIME");
    const double step = option(engine, "REPORT_STEP").toDouble();
    if (!start.isValid() || !end.isValid() || step <= 0.0)
        return 0;
    const QDateTime from = report.isValid() ? qMax(start, report) : start;
    return qMax<qint64>(0, qint64(double(from.secsTo(end)) / step));
}

} // namespace openswmmvis::simulation
