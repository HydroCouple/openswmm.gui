/**
 * @file      xsectrecord.h
 * @brief     A link's whole cross section as Undo keeps it, shared by the Attribute Table and the
 *            link editor.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * A named profile (an IRREGULAR transect, a STREET, a POLYGON's XPOLYGON curve, a CUSTOM
 * section's SHAPE curve) is kept by name and resolved to its index when written, so an Undo step
 * still finds it after other profiles were added or deleted. Defined beside the Attribute Table's
 * section Undo (swmmattributetablemodel.cpp).
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_UI_PROPERTIES_XSECTRECORD_H
#define OPENSWMMVIS_UI_PROPERTIES_XSECTRECORD_H

#include <openswmm/engine/openswmm_engine.h>

#include <QString>

namespace openswmmvis
{

// The engine retains all four authored geometry slots. Named profile identities must
// be resolved again during replay because registry positions can change.
struct XsectRecord {
    int linkType = -1, regulatorType = -1;
    int shape = -1;
    double geom[4]{};
    int barrels = 1;
    QString profileName;
};

/*! Read link \p link's section.
 * @return False for an unknown link, a shape without a name, or a named profile that cannot be
 *   named (a POLYGON boundary with no curve could not be restored by Undo). */
bool readLinkXsectRecord(SWMM_Engine engine, const QString &link, XsectRecord &record);

/*! Write \p record to link \p link, resolving its profile by name, and read it back.
 * @return False when the engine refused a field or kept something else. A barrel-only change
 *   does not rebuild the section. */
bool writeLinkXsectRecord(SWMM_Engine engine, const QString &link, const XsectRecord &record);

} // namespace openswmmvis

#endif // OPENSWMMVIS_UI_PROPERTIES_XSECTRECORD_H
