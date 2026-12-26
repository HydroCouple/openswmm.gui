/**
 * @file      savedprofiles.cpp
 * @brief     One list of saved profiles: the project's (OSWP) and the model's [PROFILES].
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */
#include "project/savedprofiles.h"

#include <QSet>

namespace openswmmvis::project
{
QVector<SavedProfileEntry>
savedProfileEntries(const QVector<ProfileSection::Definition> &definitions,
                    const QList<ModelProfile> &modelProfiles)
{
    using ProfileSection::ProfileKind;
    QSet<QString> modelNames;
    for (const auto &profile : modelProfiles)
        modelNames.insert(profile.name);

    QVector<SavedProfileEntry> entries;
    QSet<QString> savedNetworkTitles;
    for (const auto &definition : definitions) {
        SavedProfileEntry entry;
        entry.name = definition.title.isEmpty() ? definition.id : definition.title;
        entry.kind = definition.kind;
        entry.definitionId = definition.id;
        if (definition.kind == ProfileKind::Network) {
            entry.links = definition.networkLinks;
            savedNetworkTitles.insert(definition.title);
            if (modelNames.contains(definition.title))
                entry.origin = SavedProfileEntry::Origin::ProjectAndModel;
        }
        entries.append(entry);
    }
    for (const auto &profile : modelProfiles) {
        if (savedNetworkTitles.contains(profile.name))
            continue;
        SavedProfileEntry entry;
        entry.name = profile.name;
        entry.kind = ProfileKind::Network;
        entry.origin = SavedProfileEntry::Origin::Model;
        entry.links = profile.links;
        entries.append(entry);
    }
    return entries;
}
} // namespace openswmmvis::project
