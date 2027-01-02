/**
 * @file      culvertconduit.cpp
 * @brief     The conduit a culvert code is chosen for, read from the engine or shared by several.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/properties/culvertconduit.h"

#include "core/unitsystem.h"
#include "ui/sectionview/xsectsampler.h"

#include <openswmm/engine/openswmm_links.h>

#include <algorithm>

namespace openswmmvis::ui
{

CulvertConduit culvertConduitOf(SWMM_Engine engine, int linkIdx)
{
    CulvertConduit conduit;
    int shape = -1;
    double rise = 0.0, geom2 = 0.0, geom3 = 0.0, geom4 = 0.0;
    if (!engine || linkIdx < 0 ||
        swmm_link_get_xsect(engine, linkIdx, &shape, &rise, &geom2, &geom3, &geom4) != SWMM_OK ||
        shape < 0)
        return conduit;
    conduit.xsectShape = shape;
    conduit.outline = sectionview::XsectSampler::fromLink(engine, linkIdx).outline(128);
    const QString unit = UnitSystem::instance()->lengthLabel();
    conduit.rise = QStringLiteral("D %1 %2").arg(rise, 0, 'f', 2).arg(unit);
    const bool circular = shape == SWMM_XSECT_CIRCULAR || shape == SWMM_XSECT_FILLED_CIRCULAR ||
                          shape == SWMM_XSECT_FORCE_MAIN;
    if (!circular && !conduit.outline.isEmpty())
        conduit.span = QStringLiteral("B %1 %2")
                           .arg(conduit.outline.boundingRect().width(), 0, 'f', 2)
                           .arg(unit);
    return conduit;
}

CulvertConduit sharedCulvertConduit(const QList<CulvertConduit> &conduits)
{
    if (conduits.size() == 1)
        return conduits.first();
    CulvertConduit shared;
    if (!conduits.isEmpty() &&
        std::all_of(conduits.cbegin(), conduits.cend(), [&](const CulvertConduit &conduit) {
            return conduit.xsectShape == conduits.first().xsectShape;
        }))
        shared.xsectShape = conduits.first().xsectShape;
    return shared;
}

} // namespace openswmmvis::ui
