/**
 * @file      importdefaults.h
 * @brief     FEATURE_LAYER_TO_SWMM_IMPORT — the bindings a mapping starts from: Preferences →
 *            Object Defaults values and derived-value flags for each import row.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_UI_DIALOGS_IMPORT_IMPORTDEFAULTS_H
#define OPENSWMMVIS_UI_DIALOGS_IMPORT_IMPORTDEFAULTS_H

#include "core/preferencesmanager.h"
#include "ui/dialogs/import/importmapping.h"

#include <QHash>
#include <QString>
#include <QVector>

namespace openswmmvis::import
{

/*! The bindings an import of \p kind starts from, before any column is mapped.
 *
 *  Each row that Preferences → Object Defaults covers gets that value as its default, with
 *  keywords turned into codes by the same tables the creation defaults use
 *  (ObjectDefaultsApplier::outfallTypeCode, …). The required rows the preferences do not cover get
 *  the engine's creation value (invert 0, offsets 0, the ideal pump "*"), and a curve or series row
 *  the first object of its kind in the project. The conduit length derives from the geometry; the
 *  invert, max depth and conduit offsets derive from the terrain when \p hasTerrain is set (their
 *  default stays as the fallback for points the terrain does not cover).
 * @param[in] kind Target kind.
 * @param[in] d Object defaults for the project's unit system, in project units.
 * @param[in] si True for an SI project (rain file units MM instead of IN).
 * @param[in] hasTerrain Whether the project has an active terrain.
 * @param[in] firstObjectByRefKind DataObjectRef::Kind → name of the first curve / series of that
 *   kind in the project; a kind without an entry leaves its row unbound.
 * @return One binding per pre-filled row, without source fields; rows with nothing to pre-fill
 *   (name, endpoints, tags, heat, …) are left out. Pure.
 */
[[nodiscard]] QVector<AttributeBinding>
prefilledBindings(TargetKind kind, const PreferencesManager::ObjectDefaults &d, bool si,
                  bool hasTerrain, const QHash<int, QString> &firstObjectByRefKind);

} // namespace openswmmvis::import

#endif // OPENSWMMVIS_UI_DIALOGS_IMPORT_IMPORTDEFAULTS_H
