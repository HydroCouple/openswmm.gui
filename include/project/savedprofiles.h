/**
 * @file      savedprofiles.h
 * @brief     One list of saved profiles: the project's (OSWP) and the model's [PROFILES].
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */
#ifndef OPENSWMMVIS_SAVEDPROFILES_H
#define OPENSWMMVIS_SAVEDPROFILES_H

#include "plot/profilesectionseries.h"
#include "project/modelannotations.h"

#include <QList>
#include <QMetaType>
#include <QString>
#include <QStringList>
#include <QVector>

namespace openswmmvis::project
{
/** @brief One row of the saved-profiles list. */
struct SavedProfileEntry {
    /** @brief Where the profile is saved. */
    enum class Origin { Project, Model, ProjectAndModel };
    QString name; // the title, or the ID of an untitled project entry
    ProfileSection::ProfileKind kind = ProfileSection::ProfileKind::Section;
    Origin origin = Origin::Project;
    QString definitionId; // the project entry's ID; empty for a model-only profile
    QStringList links;    // network profiles: the links followed, in order
};

/**
 * @brief List the project's saved profiles, then the model's profiles not saved in the project.
 * @param[in] definitions The project's saved profiles in store order (both kinds).
 * @param[in] modelProfiles The model's [PROFILES] entries in file order.
 * @return Project entries first in store order. A model profile whose name equals a saved network
 *         profile's title is that entry, tagged ProjectAndModel (the project's copy is the one
 *         opened). Other model profiles follow in file order as network entries. A 2D section never
 *         merges with a model profile.
 */
QVector<SavedProfileEntry>
savedProfileEntries(const QVector<ProfileSection::Definition> &definitions,
                    const QList<ModelProfile> &modelProfiles);

} // namespace openswmmvis::project

Q_DECLARE_METATYPE(openswmmvis::project::SavedProfileEntry)

#endif // OPENSWMMVIS_SAVEDPROFILES_H
