/**
 * @file      culvertconduit.h
 * @brief     The conduit a culvert code is chosen for: its barrel shape, cross-section outline and
 *            rise and span, read from the engine for one conduit or shared by several.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * The culvert code chooser (CulvertCodeDialog) marks the codes whose HDS-5 chart suits the
 * barrel and draws the conduit's own section in its preview. Its entry points (the Properties
 * cell, the Attribute Table cell and Apply Value, a multi-selection) describe the conduit with
 * this. The Attribute Table supplies it on the Culvert Code column through kCulvertConduitRole.
 * Workplan: workplans/CULVERT_CODE_EDITOR_2026-12-06.md
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_UI_PROPERTIES_CULVERTCONDUIT_H
#define OPENSWMMVIS_UI_PROPERTIES_CULVERTCONDUIT_H

#include <QList>
#include <QMetaType>
#include <QPolygonF>
#include <QString>

#include <openswmm/engine/openswmm_callbacks.h> // SWMM_Engine typedef

namespace openswmmvis::ui
{

/*! The conduit a code is chosen for, as far as it is known. */
struct CulvertConduit {
    int xsectShape = -1; ///< SWMM_XSECT_*; -1 when unknown or the selected conduits differ
    QPolygonF outline;   ///< its cross-section (any units, y up); empty when unknown
    QString rise;        ///< its height with units, for example "D 3.00 ft"; empty when unknown
    QString span;        ///< its width with units; empty when unknown
};

/*! @return Link @p linkIdx of @p engine described: its shape, outline, rise ("D") and, unless the
 *  barrel is circular, span ("B") in the project's length unit. Empty when it has no
 *  cross-section. */
[[nodiscard]] CulvertConduit culvertConduitOf(SWMM_Engine engine, int linkIdx);

/*! @return What @p conduits have in common: one conduit whole, several only their shape when it
 *  is the same (no outline, rise or span), otherwise nothing. */
[[nodiscard]] CulvertConduit sharedCulvertConduit(const QList<CulvertConduit> &conduits);

} // namespace openswmmvis::ui

Q_DECLARE_METATYPE(openswmmvis::ui::CulvertConduit)

#endif // OPENSWMMVIS_UI_PROPERTIES_CULVERTCONDUIT_H
