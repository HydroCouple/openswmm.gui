/**
 * @file      resultdescriptor.cpp
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Y2b-1 (amendment D-Y4) — descriptor labels + the kind-keyed list.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "plot/resultdescriptor.h"

#include "layers/speciesattributes.h"

namespace openswmmvis::plot
{

QString ResultDescriptor::label() const
{
    if (isObservation())
        return observationLabel.isEmpty() ? observationKey : observationLabel;
    // V0: a run's catalog may attach its picker label (kind badge) and units.
    if (isSpecies())
        return variableLabel.isEmpty() ? OpenSWMMVis::Species::speciesDisplayLabel(species)
                                       : variableLabel;
    if (isMeshVariable())
        return variableLabel.isEmpty() ? variableKey : variableLabel;
    return labelFor(attr);
}

QString ResultDescriptor::unitLabel(UnitSystem u, const QString &concentrationUnit,
                                    int flowUnits) const
{
    if (isObservation())
        return observationUnits;
    if (isSpecies())
        return variableUnits.isEmpty()
                   ? OpenSWMMVis::Species::speciesUnitLabel(species, concentrationUnit)
                   : variableUnits;
    if (isMeshVariable())
        return variableUnits;
    return unitsFor(attr, u, flowUnits);
}

QString sdkVariableKey(const ResultDescriptor &descriptor)
{
    if (descriptor.isSpecies())
        return "species:" + descriptor.species;
    if (descriptor.isMeshVariable())
        return "mesh:" + descriptor.variableKey;
    return "fixed:" + QString::number(static_cast<int>(descriptor.attr));
}

QString sdkVariableUnits(const ResultDescriptor &descriptor, int flowUnits)
{
    if (descriptor.isSpecies())
        return {};
    const UnitSystem system = flowUnits >= 0 ? unitSystemFromFlowUnits(flowUnits) : UnitSystem::US;
    const QString units = descriptor.unitLabel(system);
    // unitsFor() names a flow by the unit system alone; the file stores it in its flow units.
    static const char *const flows[] = {"CFS", "GPM", "MGD", "CMS", "LPS", "MLD"};
    if (flowUnits >= 0 && flowUnits <= 5 && flowUnits != 0 && flowUnits != 3 &&
        !descriptor.isMeshVariable() && units == unitsFor(PlotAttribute::LinkFlow, system))
        return QString::fromLatin1(flows[flowUnits]);
    return units;
}

} // namespace openswmmvis::plot
