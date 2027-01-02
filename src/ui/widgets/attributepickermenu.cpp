/**
 * @file      attributepickermenu.cpp
 * @brief     choices valid for a given ObjectRef::Kind.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/widgets/attributepickermenu.h"

#include "layers/swmm2dresultslayer.h"
#include "layers/swmmresultslayer.h"
#include "plot/gwnetworkexchangesource.h"
#include "plot/pollutantload.h"
#include "plot/reportseries.h"

#include <QAction>
#include <QFileInfo>
#include <QHash>
#include <QMenu>
#include <QObject>
#include <QVariant>

namespace openswmmvis::ui
{

using namespace openswmmvis::plot;

namespace
{

/*! \brief Add one action per `PlotAttribute` in \p attrs to \p menu.
 * @param[in,out] menu Required destination menu owning each new action.
 * @param[in] attrs Ordered fixed attributes to append.
 * @param[in] u Unit system used by labelWithUnits().
 * @param[in] flowUnits The run's flow-units code, or -1 (see labelWithUnits()).
 */
void addAttrActions(QMenu *menu, const QVector<PlotAttribute> &attrs, UnitSystem u,
                    int flowUnits = -1)
{
    for (PlotAttribute a : attrs) {
        QAction *act = menu->addAction(labelWithUnits(a, u, flowUnits));
        act->setData(static_cast<int>(a));
    }
}

/**
 * @brief Append a separator and All attributes action carrying the Unknown integer sentinel.
 * @param[in,out] menu Required destination menu owning the new action.
 */
void addAllAttributesEntry(QMenu *menu)
{
    menu->addSeparator();
    QAction *all = menu->addAction(QObject::tr("All attributes"));
    all->setData(static_cast<int>(PlotAttribute::Unknown)); // sentinel
}

} // namespace

QMenu *AttributePickerMenu::createForObjectKind(ObjectRef::Kind kind, UnitSystem u, QWidget *parent,
                                                const QStringList &speciesNames)
{
    // A bare name list is a catalog without unit codes (units unknown).
    QVector<results::RunSpeciesCatalog::OutputSpecies> reported;
    for (const QString &sp : speciesNames)
        reported.append({sp, -1});
    return createForObjectKind(kind, u, parent, results::RunSpeciesCatalog::build(reported));
}

QMenu *AttributePickerMenu::createForObjectKind(ObjectRef::Kind kind, UnitSystem u, QWidget *parent,
                                                const results::RunSpeciesCatalog &catalog,
                                                int flowUnitsCode)
{
    auto *menu = new QMenu(parent);
    // A known run labels in the run's own units.
    const UnitSystem runUnits = flowUnitsCode >= 0 ? unitSystemFromFlowUnits(flowUnitsCode) : u;

    switch (kind) {
    case ObjectRef::Kind::Node:
    case ObjectRef::Kind::Link:
    case ObjectRef::Kind::Subcatch:
        addAttrActions(menu, attributesForKind(kind), runUnits, flowUnitsCode);
        // Y2b-2 (amendment D-Y4) / V0: the run's species from its catalog,
        // each with its kind badge and the units the run states. Data
        // carries the NAME as a QString — descriptorFrom() tells it apart
        // from the int-typed fixed attributes.
        if (!catalog.isEmpty()) {
            menu->addSeparator();
            const bool loads = kind != ObjectRef::Kind::Subcatch && flowUnitsCode >= 0;
            for (const results::RunSpecies &s : catalog.entries()) {
                QAction *act = menu->addAction(catalog.pickerLabel(s));
                act->setData(s.name);
                if (!s.in1D()) {
                    act->setEnabled(false);
                    act->setToolTip(QObject::tr("%1 is in this run's 2D results only; the .out "
                                                "has no column for it.")
                                        .arg(s.displayLabel()));
                    continue;
                }
                if (!loads || !s.carriesLoad())
                    continue;
                // R4: load and cumulative load beside the concentration.
                const auto units =
                    plot::pollutantload::loadUnits(flowUnitsCode, s.concentrationCode);
                if (!units.valid)
                    continue;
                const bool link = kind == ObjectRef::Kind::Link;
                for (const ResultDescriptor &d :
                     {plot::pollutantload::rateDescriptor(s.name, units, link),
                      plot::pollutantload::cumulativeDescriptor(s.name, units, link)}) {
                    QAction *load = menu->addAction(
                        QStringLiteral("%1 (%2)").arg(d.variableLabel, d.variableUnits));
                    load->setData(QStringList{d.variableKey, d.variableLabel, d.variableUnits});
                    load->setToolTip(d.variableNote);
                }
            }
            menu->setToolTipsVisible(true);
        }
        break;

    // 2D mesh kinds: fixed list, no species. Callers gray out entries the
    // layer can't serve (IRunLayer::supportsAttribute) after construction.
    case ObjectRef::Kind::Mesh2DCell:
    case ObjectRef::Kind::Mesh2DEdge:
    case ObjectRef::Kind::Mesh2DVertex:
        addAttrActions(menu, attributesForKind(kind), u);
        break;

    case ObjectRef::Kind::System:
        delete menu;
        return createForSystem(u, parent, flowUnitsCode);

    default:
        delete menu;
        return nullptr;
    }

    addAllAttributesEntry(menu);
    return menu;
}

QVector<ResultDescriptor> AttributePickerMenu::execForMeshKind(ObjectRef::Kind kind,
                                                               const QPoint &globalPos,
                                                               const IRunLayer *availability,
                                                               const QString &unavailableTip)
{
    // The 2D mesh stores SI internally (Mesh2DRunLayer::unitSystem).
    QMenu *menu = createForObjectKind(kind, UnitSystem::SI);
    if (!menu)
        return {};

    QHash<QAction *, ResultDescriptor> picks;
    QAction *allAction = nullptr;
    for (QAction *act : menu->actions()) {
        if (act->isSeparator())
            continue;
        const PlotAttribute a = attributeFrom(act);
        if (a == PlotAttribute::Unknown) {
            allAction = act;
            continue;
        } // "All"
        const bool ok = !availability || availability->supportsAttribute(a);
        act->setEnabled(ok);
        if (ok)
            picks.insert(act, ResultDescriptor::forAttribute(a));
        else if (!unavailableTip.isEmpty())
            act->setToolTip(unavailableTip);
    }

    // The source's own catalog: groundwater terms, infiltration, 2D species.
    if (availability) {
        QVector<ResultDescriptor> surface, groundwater;
        for (const ResultDescriptor &d : availability->resultDescriptorsForKind(kind)) {
            if (!d.isMeshVariable())
                continue;
            (d.variableKey.startsWith(QStringLiteral("groundwater:")) ? groundwater : surface)
                .append(d);
        }
        const auto addSection = [&](const QString &title, const QVector<ResultDescriptor> &list) {
            if (list.isEmpty())
                return;
            QAction *header = menu->insertSection(allAction, title);
            Q_UNUSED(header);
            for (const ResultDescriptor &d : list) {
                const QString units = d.unitLabel(UnitSystem::SI);
                auto *act = new QAction(
                    units.isEmpty() ? d.label() : QStringLiteral("%1 (%2)").arg(d.label(), units),
                    menu);
                menu->insertAction(allAction, act);
                picks.insert(act, d);
            }
        };
        addSection(QObject::tr("Surface results"), surface);
        addSection(QObject::tr("Groundwater results"), groundwater);
        if (allAction && (!surface.isEmpty() || !groundwater.isEmpty()))
            menu->insertSeparator(allAction);
    }
    menu->setToolTipsVisible(true);

    QVector<ResultDescriptor> chosen;
    if (QAction *picked = menu->exec(globalPos)) {
        if (picked == allAction) {
            // Menu order, so "All" plots read top to bottom like the menu.
            for (QAction *act : menu->actions())
                if (picks.contains(act))
                    chosen.push_back(picks.value(act));
        } else if (picks.contains(picked)) {
            chosen.push_back(picks.value(picked));
        }
    }
    delete menu;
    return chosen;
}

results::RunSpeciesCatalog AttributePickerMenu::runCatalog(const SWMMResultsLayer *results,
                                                           const SWMM2DResultsLayer *mesh)
{
    const auto meshVariables =
        mesh ? mesh->resultVariables() : QVector<openswmmvis::io::Mesh2DResultVariable>{};
    if (results)
        return results->speciesCatalog(meshVariables);
    return results::RunSpeciesCatalog::build({}, meshVariables, {}, mesh != nullptr);
}

QMenu *AttributePickerMenu::createForSystem(UnitSystem u, QWidget *parent, int flowUnitsCode)
{
    auto *menu = new QMenu(parent);
    addAttrActions(menu, systemPlotAttributes(),
                   flowUnitsCode >= 0 ? unitSystemFromFlowUnits(flowUnitsCode) : u, flowUnitsCode);
    return menu;
}

void AttributePickerMenu::appendGroundwaterExchange(QMenu *menu, const SWMM2DResultsLayer *results,
                                                    const QString &node)
{
    // Saved runs only: a live source has no path, its file is still growing.
    const QString path = results && results->source() ? results->source()->sourcePath() : QString();
    if (!menu || path.isEmpty())
        return;
    GwNetworkExchangeSource exchange;
    if (!exchange.open(path))
        return;
    // Keep "All attributes" last — it fans out over the .out run only.
    QAction *allAction = nullptr;
    for (QAction *act : menu->actions())
        if (act->data().typeId() == QMetaType::Int &&
            act->data().toInt() == static_cast<int>(PlotAttribute::Unknown))
            allAction = act;
    menu->insertSection(allAction, QObject::tr("Groundwater exchange (saved 2D results)"));
    const bool enrolled = exchange.hasNode(node);
    for (const ResultDescriptor &d : exchange.nodeDescriptors()) {
        auto *act =
            new QAction(QStringLiteral("%1 (%2)").arg(d.variableLabel, d.variableUnits), menu);
        act->setData(QStringList{d.variableKey, d.variableLabel, d.variableUnits});
        act->setEnabled(enrolled);
        act->setToolTip(
            enrolled ? QObject::tr("Read from groundwater_node_exchange_cum in %1. Positive = "
                                   "out of the aquifer into the node; the rate is the change "
                                   "over each report interval.")
                           .arg(QFileInfo(path).fileName())
                     : QObject::tr("Node %1 has no [2D_AQUIFER_NODE] bed in the saved 2D "
                                   "results, so its exchange is missing (not zero).")
                           .arg(node));
        menu->insertAction(allAction, act);
    }
    if (allAction)
        menu->insertSeparator(allAction);
    menu->setToolTipsVisible(true);
}

void AttributePickerMenu::appendReportSeries(QMenu *menu, const IRunLayer &run,
                                             const ObjectRef &ref)
{
    if (!menu)
        return;
    QAction *allAction = nullptr;
    for (QAction *act : menu->actions())
        if (act->data().typeId() == QMetaType::Int &&
            act->data().toInt() == static_cast<int>(PlotAttribute::Unknown))
            allAction = act;
    const auto addEntry = [menu](QMenu *to, const QString &text, const QStringList &data,
                                 const QString &note = QString()) {
        auto *act = new QAction(text, menu);
        act->setData(data);
        act->setToolTip(note);
        to->addAction(act);
    };
    QMenu *top = nullptr, *group = nullptr;
    QString topName, groupName, groupKey;
    const auto closeGroup = [&] {
        if (!group)
            return;
        group->addSeparator();
        addEntry(group, QObject::tr("All of %1").arg(groupName), {groupKey, groupName, QString()});
        group = nullptr;
    };
    for (const ResultDescriptor &d : run.resultDescriptorsFor(ref)) {
        const QStringList path = plot::reportseries::groupPath(d.variableKey);
        if (path.isEmpty())
            continue;
        const QString key = plot::reportseries::groupKey(d.variableKey);
        if (key != groupKey)
            closeGroup();
        if (path[0] != topName) {
            top = new QMenu(path[0], menu);
            top->setToolTipsVisible(true);
            menu->insertMenu(allAction, top);
            topName = path[0];
        }
        if (key != groupKey) {
            groupName = path.last();
            if (path.size() > 1) {
                if (groupKey.isEmpty())
                    top->addSeparator();
                group = top->addMenu(groupName);
                group->setToolTipsVisible(true);
            } else if (!key.isEmpty()) {
                group = top;
            }
            groupKey = key;
        }
        const QString text = plot::reportseries::shortLabel(d.variableKey);
        addEntry(group ? group : top,
                 d.variableUnits.isEmpty() ? text
                                           : QStringLiteral("%1 (%2)").arg(text, d.variableUnits),
                 {d.variableKey, d.variableLabel, d.variableUnits}, d.variableNote);
    }
    closeGroup();
    if (top && allAction)
        menu->insertSeparator(allAction);
}

PlotAttribute AttributePickerMenu::attributeFrom(const QAction *action)
{
    if (!action)
        return PlotAttribute::Unknown;
    bool ok = false;
    const int v = action->data().toInt(&ok);
    if (!ok)
        return PlotAttribute::Unknown;
    return static_cast<PlotAttribute>(v);
}

openswmmvis::plot::ResultDescriptor AttributePickerMenu::descriptorFrom(const QAction *action)
{
    using openswmmvis::plot::ResultDescriptor;
    if (!action)
        return ResultDescriptor{};
    const QVariant v = action->data();
    if (v.typeId() == QMetaType::QString)
        return ResultDescriptor::forSpecies(v.toString());
    // appendGroundwaterExchange: {key, label, units} of a 2D-results series.
    if (v.typeId() == QMetaType::QStringList) {
        const QStringList d = v.toStringList();
        return d.size() == 3 ? ResultDescriptor::forMeshVariable(d[0], d[1], d[2])
                             : ResultDescriptor{};
    }
    bool ok = false;
    const int a = v.toInt(&ok);
    if (!ok)
        return ResultDescriptor{};
    // PlotAttribute::Unknown (the "All attributes" sentinel) maps to an
    // invalid descriptor on purpose — same sentinel, richer type.
    return ResultDescriptor::forAttribute(static_cast<openswmmvis::plot::PlotAttribute>(a));
}

} // namespace openswmmvis::ui
