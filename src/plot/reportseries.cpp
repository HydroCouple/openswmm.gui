/**
 * @file      reportseries.cpp
 * @brief     The optional series of [REPORT] SERIES as plot descriptors (see header).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "plot/reportseries.h"

#include <QObject>
#include <QUrl>

namespace openswmmvis::plot::reportseries
{

namespace
{

QString encoded(const QString &text)
{
    return QString::fromLatin1(QUrl::toPercentEncoding(text));
}

QString decoded(const QString &text)
{
    return QUrl::fromPercentEncoding(text.toLatin1());
}

bool isRdii(const Part &part)
{
    return part.objectType == QLatin1String("NODE") || part.objectType == QLatin1String("RDII");
}

/// "washoff:TSS" as {"washoff", "TSS"}; a pollutant's name may hold a colon.
QStringList kindAndPollutant(const QString &variable)
{
    const qsizetype colon = variable.indexOf(QLatin1Char(':'));
    return colon < 0 ? QStringList{variable}
                     : QStringList{variable.left(colon), variable.mid(colon + 1)};
}

/// One series of the families beside RDII and land uses.
struct Other {
    const char *objectType, *variable, *family, *text;
    const char *note = nullptr;
};

constexpr const char *kInflowTotal = "inflow";

constexpr Other kOthers[] = {
    {"NODE", kInflowTotal, "inflows", QT_TRANSLATE_NOOP("QObject", "Inflow parts")},
    {"NODE", "inflow_runoff", "inflows", QT_TRANSLATE_NOOP("QObject", "Runoff inflow")},
    {"NODE", "inflow_groundwater", "inflows", QT_TRANSLATE_NOOP("QObject", "Groundwater inflow")},
    {"NODE", "inflow_external", "inflows", QT_TRANSLATE_NOOP("QObject", "External inflow")},
    {"NODE", "inflow_dry_weather", "inflows", QT_TRANSLATE_NOOP("QObject", "Dry weather inflow")},
    {"NODE", "inflow_interface", "inflows",
     QT_TRANSLATE_NOOP("QObject", "Inflow from an interface file")},
    {"NODE", "inflow_lid_drain", "inflows", QT_TRANSLATE_NOOP("QObject", "LID drain inflow")},
    {"NODE", "inflow_2d", "inflows", QT_TRANSLATE_NOOP("QObject", "Inflow from the 2D surface")},
    {"NODE", "outflow", "balance", QT_TRANSLATE_NOOP("QObject", "Outflow"),
     QT_TRANSLATE_NOOP("QObject", "Everything that leaves the node, losses included.")},
    {"NODE", "losses", "balance", QT_TRANSLATE_NOOP("QObject", "Losses"),
     QT_TRANSLATE_NOOP("QObject", "Evaporation and seepage.")},
    {"NODE", "evaporation", "storage", QT_TRANSLATE_NOOP("QObject", "Evaporation")},
    {"NODE", "exfiltration", "storage", QT_TRANSLATE_NOOP("QObject", "Exfiltration")},
    {"NODE", "residence_time", "storage", QT_TRANSLATE_NOOP("QObject", "Residence time")},
    {"LINK", "setting", "control", QT_TRANSLATE_NOOP("QObject", "Setting")},
    {"LINK", "target_setting", "control", QT_TRANSLATE_NOOP("QObject", "Target setting")},
    {"LINK", "froude", "regime", QT_TRANSLATE_NOOP("QObject", "Froude number")},
    {"LINK", "flow_class", "regime", QT_TRANSLATE_NOOP("QObject", "Flow class"),
     QT_TRANSLATE_NOOP("QObject", "0 dry, 1 upstream end dry, 2 downstream end dry, 3 subcritical, "
                                  "4 supercritical, 5 upstream critical, 6 downstream critical.")},
    {"LINK", "evaporation", "losses", QT_TRANSLATE_NOOP("QObject", "Evaporation")},
    {"LINK", "seepage", "losses", QT_TRANSLATE_NOOP("QObject", "Seepage")},
    {"INLET", "approach_flow", "inlets", QT_TRANSLATE_NOOP("QObject", "Approach flow")},
    {"INLET", "captured_flow", "inlets", QT_TRANSLATE_NOOP("QObject", "Captured flow")},
    {"INLET", "bypass_flow", "inlets", QT_TRANSLATE_NOOP("QObject", "Bypassed flow")},
    {"INLET", "backflow", "inlets", QT_TRANSLATE_NOOP("QObject", "Backflow")},
    {"LID", "surface_depth", "lid", QT_TRANSLATE_NOOP("QObject", "Surface depth")},
    {"LID", "pavement_depth", "lid", QT_TRANSLATE_NOOP("QObject", "Pavement depth")},
    {"LID", "storage_depth", "lid", QT_TRANSLATE_NOOP("QObject", "Storage depth")},
    {"LID", "soil_moisture", "lid", QT_TRANSLATE_NOOP("QObject", "Soil moisture")},
    {"LID", "surface_outflow", "lid", QT_TRANSLATE_NOOP("QObject", "Surface outflow")},
    {"LID", "drain_flow", "lid", QT_TRANSLATE_NOOP("QObject", "Drain flow")},
    {"LID", "evaporation", "lid", QT_TRANSLATE_NOOP("QObject", "Evaporation")},
    {"LID", "infiltration", "lid", QT_TRANSLATE_NOOP("QObject", "Infiltration"),
     QT_TRANSLATE_NOOP("QObject", "Into the native soil.")},
    {"LID", "total_inflow", "lid", QT_TRANSLATE_NOOP("QObject", "Total inflow")},
    {"LID", "surface_infiltration", "lid", QT_TRANSLATE_NOOP("QObject", "Surface infiltration"),
     QT_TRANSLATE_NOOP("QObject", "From the unit's surface into its soil.")},
    {"LID", "pavement_percolation", "lid", QT_TRANSLATE_NOOP("QObject", "Pavement percolation")},
    {"LID", "soil_percolation", "lid", QT_TRANSLATE_NOOP("QObject", "Soil percolation")},
    {"SUBCATCH", "ponded_depth", "surface", QT_TRANSLATE_NOOP("QObject", "Ponded depth"),
     QT_TRANSLATE_NOOP("QObject", "On the part without LID units.")},
    {"SUBCATCH", "runon", "surface", QT_TRANSLATE_NOOP("QObject", "Run-on")},
};

const Other *otherOf(const Part &part)
{
    for (const Other &o : kOthers)
        if (part.variable == QLatin1String(o.variable) &&
            part.objectType == QLatin1String(o.objectType))
            return &o;
    return nullptr;
}

/// Where a family sits under its object.
QString familyText(const Other &o)
{
    const QLatin1String family(o.family);
    if (family == QLatin1String("inflows"))
        return QObject::tr("Inflow parts");
    if (family == QLatin1String("balance"))
        return QObject::tr("Outflow and losses");
    if (family == QLatin1String("storage"))
        return QObject::tr("Storage");
    if (family == QLatin1String("control"))
        return QObject::tr("Control");
    if (family == QLatin1String("regime"))
        return QObject::tr("Flow regime");
    if (family == QLatin1String("losses"))
        return QObject::tr("Losses");
    if (family == QLatin1String("inlets"))
        return QObject::tr("Inlets");
    if (family == QLatin1String("lid"))
        return QObject::tr("LID units");
    return QObject::tr("Surface");
}

/// The variable's text; empty when it is not one of the optional series.
QString variableText(const Part &part)
{
    if (const Other *o = otherOf(part))
        return QObject::tr(o->text);
    if (part.objectType == QLatin1String("NODE"))
        return part.variable == QLatin1String("rdii_inflow") ? QObject::tr("Total RDII inflow")
                                                             : QString();
    if (part.objectType == QLatin1String("RDII")) {
        if (part.variable == QLatin1String("rdii_flow"))
            return QObject::tr("Total flow");
        if (part.variable == QLatin1String("rdii_flow_short"))
            return QObject::tr("Short response");
        if (part.variable == QLatin1String("rdii_flow_medium"))
            return QObject::tr("Medium response");
        if (part.variable == QLatin1String("rdii_flow_long"))
            return QObject::tr("Long response");
        return {};
    }
    const QStringList names = kindAndPollutant(part.variable);
    if (names.size() != 2 || kindOf(part.objectType) != ObjectRef::Kind::Subcatch)
        return {};
    const bool whole = part.objectType == QLatin1String("SUBCATCH");
    if (names[0] == QLatin1String("buildup"))
        return QObject::tr("%1 buildup").arg(names[1]);
    if (names[0] == QLatin1String("washoff") && !whole)
        return QObject::tr("%1 washoff").arg(names[1]);
    if (names[0] == QLatin1String("washoff_load") && whole)
        return QObject::tr("%1 washoff").arg(names[1]);
    if (names[0] == QLatin1String("ponded_load") && whole)
        return QObject::tr("%1 washoff from rain and run-on").arg(names[1]);
    return {};
}

} // namespace

bool onSomeObjects(const Part &part)
{
    return !part.subId.isEmpty() || otherOf(part);
}

ObjectRef::Kind kindOf(const QString &objectType)
{
    if (objectType == QLatin1String("NODE") || objectType == QLatin1String("RDII"))
        return ObjectRef::Kind::Node;
    if (objectType == QLatin1String("LINK") || objectType == QLatin1String("INLET"))
        return ObjectRef::Kind::Link;
    if (objectType == QLatin1String("SUBCATCH") || objectType == QLatin1String("COVERAGE") ||
        objectType == QLatin1String("LID"))
        return ObjectRef::Kind::Subcatch;
    return ObjectRef::Kind::Unknown;
}

ResultDescriptor descriptor(const Part &part, const QString &units)
{
    const QString text = variableText(part);
    if (text.isEmpty())
        return {};
    ResultDescriptor d;
    if (const Other *o = otherOf(part)) {
        d.variableKey = QStringLiteral("series:%1:%2:%3")
                            .arg(QLatin1String(o->family), encoded(part.subId), part.variable);
        d.variableLabel = part.subId.isEmpty() ? text : QObject::tr("%1: %2").arg(part.subId, text);
        if (o->note)
            d.variableNote = QObject::tr(o->note);
    } else if (isRdii(part)) {
        d.variableKey =
            QStringLiteral("rdii:%1:%2").arg(encoded(part.subId), encoded(part.variable));
        d.variableLabel =
            part.subId.isEmpty() ? text : QObject::tr("RDII %1: %2").arg(part.subId, text);
    } else {
        const QStringList names = kindAndPollutant(part.variable);
        d.variableKey = QStringLiteral("landuse:%1:%2:%3")
                            .arg(encoded(part.subId), encoded(names[0]), encoded(names[1]));
        d.variableLabel = part.subId.isEmpty() ? text : QObject::tr("%1: %2").arg(part.subId, text);
        d.variableNote = names[0] == QLatin1String("buildup")
                             ? QObject::tr("Mass on the ground.")
                             : QObject::tr("As it leaves the surface, before any LID units.");
    }
    d.variableUnits = units == QLatin1String("-") ? QString() : units;
    return d;
}

Part parseKey(const QString &key)
{
    const QStringList f = key.split(QLatin1Char(':'));
    Part part;
    if (f.size() == 3 && f[0] == QLatin1String("rdii")) {
        part.subId = decoded(f[1]);
        part.variable = decoded(f[2]);
        part.objectType = part.subId.isEmpty() ? QStringLiteral("NODE") : QStringLiteral("RDII");
    } else if (f.size() == 4 && f[0] == QLatin1String("landuse")) {
        part.subId = decoded(f[1]);
        part.variable = decoded(f[2]) + QLatin1Char(':') + decoded(f[3]);
        part.objectType =
            part.subId.isEmpty() ? QStringLiteral("SUBCATCH") : QStringLiteral("COVERAGE");
    } else if (f.size() == 4 && f[0] == QLatin1String("series")) {
        for (const Other &o : kOthers)
            if (f[1] == QLatin1String(o.family) && f[3] == QLatin1String(o.variable))
                part = {QString::fromLatin1(o.objectType), decoded(f[2]), f[3]};
    }
    return variableText(part).isEmpty() ? Part{} : part;
}

QStringList groupPath(const QString &key)
{
    const Part part = parseKey(key);
    if (!part.isValid())
        return {};
    const Other *other = otherOf(part);
    QStringList path{other          ? familyText(*other)
                     : isRdii(part) ? QObject::tr("RDII")
                                    : QObject::tr("Land uses")};
    if (!part.subId.isEmpty())
        path.append(part.subId);
    return path;
}

QString shortLabel(const QString &key)
{
    return variableText(parseKey(key));
}

QString groupKey(const QString &key)
{
    const Part part = parseKey(key);
    if (otherOf(part))
        return key.section(QLatin1Char(':'), 0, 2) + QLatin1Char(':');
    return part.subId.isEmpty() ? QString()
                                : key.section(QLatin1Char(':'), 0, 1) + QLatin1Char(':');
}

bool isGroupKey(const QString &key)
{
    return key.endsWith(QLatin1Char(':')) &&
           (key.startsWith(QLatin1String("rdii:")) || key.startsWith(QLatin1String("landuse:")) ||
            key.startsWith(QLatin1String("series:")));
}

QVector<ResultDescriptor> choicesOf(const IRunLayer &run, const ObjectRef &ref, const QString &key)
{
    const bool group = isGroupKey(key);
    QVector<ResultDescriptor> out;
    for (const ResultDescriptor &d :
         group ? run.resultDescriptorsFor(ref) : run.resultDescriptorsForKind(ref.kind))
        if (group ? d.variableKey.startsWith(key) : !parseKey(d.variableKey).isValid())
            out.append(d);
    return out;
}

QString wholeOf(const QString &key)
{
    Part whole = parseKey(key);
    // A node's RDII inflow is one of its inflows, and the total of its unit hydrograph groups.
    if (const Other *o = otherOf(whole)) {
        if (QLatin1String(o->family) != QLatin1String("inflows"))
            return {};
        whole.variable = QLatin1String(kInflowTotal);
    } else if (whole.objectType == QLatin1String("NODE")) {
        whole.variable = QLatin1String(kInflowTotal);
    } else if (whole.objectType == QLatin1String("RDII")) {
        whole.variable = QStringLiteral("rdii_flow");
    } else if (kindOf(whole.objectType) == ObjectRef::Kind::Subcatch) {
        const QStringList names = kindAndPollutant(whole.variable);
        const bool buildup = names[0] == QLatin1String("buildup");
        whole = {QStringLiteral("SUBCATCH"),
                 {},
                 (buildup ? QStringLiteral("buildup:") : QStringLiteral("washoff_load:")) +
                     names[1]};
    } else {
        return {};
    }
    return descriptor(whole, {}).variableKey;
}

} // namespace openswmmvis::plot::reportseries
