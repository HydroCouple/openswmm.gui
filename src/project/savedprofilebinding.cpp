/**
 * @file      savedprofilebinding.cpp
 * @brief     Ties an open profile to its entry in the project's saved profiles.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */
#include "project/savedprofilebinding.h"

#include "project/profilesectionstore.h"

#include <QUuid>

namespace openswmmvis::project
{
namespace
{
bool fail(QString *error, const QString &why)
{
    if (error)
        *error = why;
    return false;
}
} // namespace

SavedProfileBinding::SavedProfileBinding(ProfileSectionStore *store, Capture capture, Apply apply,
                                         QObject *parent)
    : QObject(parent), m_store(store), m_capture(std::move(capture)), m_apply(std::move(apply))
{
    if (store)
        connect(store, &ProfileSectionStore::definitionsChanged, this,
                &SavedProfileBinding::onStoreChanged);
}

ProfileSection::Definition SavedProfileBinding::current() const
{
    auto definition = m_capture();
    definition.id = m_id;
    definition.title = m_name;
    return definition;
}

const ProfileSection::Definition *SavedProfileBinding::entry(const QString &id) const
{
    if (!m_store || id.isEmpty())
        return nullptr;
    for (const auto &definition : m_store->definitions())
        if (definition.id == id)
            return &definition;
    return nullptr;
}

bool SavedProfileBinding::write(const ProfileSection::Definition &definition, QString *error)
{
    m_writing = true;
    const bool ok = m_store && m_store->saveDefinition(definition, error);
    m_writing = false;
    return ok;
}

bool SavedProfileBinding::show(const ProfileSection::Definition &definition, QString *error)
{
    m_applying = true;
    const bool ok = m_apply(definition, error);
    m_applying = false;
    return ok;
}

bool SavedProfileBinding::open(const QString &id, QString *error)
{
    if (!m_store)
        return fail(error, tr("There is no project to open the profile from."));
    const auto *saved = entry(id);
    if (!saved)
        return fail(error, tr("The saved profile is no longer in the project."));
    const auto definition = *saved;
    if (!show(definition, error))
        return false;
    m_id = definition.id;
    m_name = definition.title;
    m_revertPoint = definition;
    emit bindingChanged();
    return true;
}

bool SavedProfileBinding::saveAs(const QString &name, QString *error)
{
    if (!m_store)
        return fail(error, tr("Open a project to save profiles in it."));
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty())
        return fail(error, tr("The profile needs a name."));
    auto definition = m_capture();
    definition.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    definition.title = trimmed;
    if (!write(definition, error))
        return false;
    m_id = definition.id;
    m_name = trimmed;
    m_revertPoint = *entry(m_id);
    emit bindingChanged();
    return true;
}

bool SavedProfileBinding::save(QString *error)
{
    if (!isSaved())
        return fail(error, tr("Name the profile to save it."));
    if (!write(current(), error))
        return false;
    m_revertPoint = *entry(m_id);
    return true;
}

bool SavedProfileBinding::revert(QString *error)
{
    if (!canRevert())
        return fail(error, tr("The profile has not been saved."));
    auto definition = m_revertPoint;
    definition.title = m_name;
    if (!show(definition, error))
        return false;
    return write(current(), error);
}

bool SavedProfileBinding::rename(const QString &name, QString *error)
{
    if (!isSaved())
        return fail(error, tr("The profile has not been saved."));
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty())
        return fail(error, tr("The profile needs a name."));
    const QString previous = m_name;
    m_name = trimmed;
    if (!write(current(), error)) {
        m_name = previous;
        return false;
    }
    emit bindingChanged();
    return true;
}

void SavedProfileBinding::captureChanged()
{
    if (!isSaved() || m_applying)
        return;
    QString error;
    if (!write(current(), &error))
        emit saveFailed(error);
}

void SavedProfileBinding::onStoreChanged()
{
    if (m_writing || !isSaved())
        return;
    const auto *saved = entry(m_id);
    if (!saved) {
        m_id.clear();
        m_name.clear();
        m_revertPoint = {};
        emit bindingChanged();
        return;
    }
    if (saved->title != m_name) {
        m_name = saved->title;
        emit renamed(m_name);
        emit bindingChanged();
    }
}

} // namespace openswmmvis::project
