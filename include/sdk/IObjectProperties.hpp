/**
 * @file IObjectProperties.hpp
 * @brief The properties of a model object by the names IEditScope::setAttribute() takes.
 * @details Optional SDK 1.15 GUI-thread capability, discovered with qobject_cast on
 * ExtensionHost::lifetime(). It lists what the Properties panel can edit, with the current values,
 * so that an extension can show a change before it makes it.
 * Existing vtables are unchanged.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once
#include <QList>
#include <QObject>
#include <QStringList>
#include <QUuid>
#include <QVariant>

/** @brief Frozen Qt identity for object properties. */
#define OPENSWMM_OBJECT_PROPERTIES_IID "io.opensimulator.openswmm.IObjectProperties/1.0"

namespace OpenSWMM::Sdk
{
/** @brief One property of an object. */
struct ObjectProperty
{
    QString name;          ///< The field of IEditScope::setAttribute().
    QVariant value;        ///< Current value: a bool, a number or text, in the project's units.
    QStringList choices;   ///< Names a choice accepts; empty for other properties.
    bool writable = false; ///< Whether setAttribute() may set it.
};
/** @brief Object properties; GUI thread only. */
class IObjectProperties
{
public:
    /** @brief Destroy an implementation; extensions borrow this host-owned service. */
    virtual ~IObjectProperties() = default;
    /** @brief List an object's properties.
     * @param[in] sessionId Model session from ISessionEvents.
     * @param[in] category node, link, subcatchment or gage.
     * @param[in] name Object name.
     * @return Copies, in the panel's order; empty for a model that is not ready, in a run or
     * being edited, and for an object it does not have. */
    virtual QList<ObjectProperty> objectProperties(const QUuid &sessionId, const QString &category,
                                                   const QString &name) const = 0;
};
} // namespace OpenSWMM::Sdk
Q_DECLARE_INTERFACE(OpenSWMM::Sdk::IObjectProperties, OPENSWMM_OBJECT_PROPERTIES_IID)
