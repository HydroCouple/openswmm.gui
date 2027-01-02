/**
 * @file IStatusBarItems.hpp
 * @brief Show short text items in the application's status bar.
 * @details Optional SDK 1.13 capability, discovered with qobject_cast on ExtensionHost::lifetime().
 * An extension can keep a line of state in view, such as the Python version and environment it
 * runs. Items carry text and a tooltip only: an extension never hands a widget to the status bar.
 * The application shows them before its own permanent status bar widgets, and removes an
 * extension's items when the extension stops. Items give way first: when the bar is short of
 * room, they shrink before the application's widgets, down to an ellipsis, and show as much of
 * their text as fits, ending in "…". Existing vtables are unchanged.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once
#include <QObject>
#include <QString>

/** @brief Frozen Qt identity for status bar items. */
#define OPENSWMM_STATUS_BAR_ITEMS_IID "io.opensimulator.openswmm.IStatusBarItems/1.0"

namespace OpenSWMM::Sdk
{
/** @brief Frozen optional capability for an extension's own status bar text; GUI thread. */
class IStatusBarItems
{
public:
    /** @brief Destroy an implementation; extensions borrow the host-owned capability. */
    virtual ~IStatusBarItems() = default;
    /** @brief Show an item, or change the text and tooltip of one this extension shows.
     * @param[in] id Extension-local identity; the host qualifies it with the extension's id, so
     * two extensions may use the same one.
     * @param[in] text The item's text, shown literally (never as rich text); put the essentials
     * first, since a short bar shows only the start.
     * @param[in] toolTip Optional tooltip, also literal; empty clears it.
     * @return False for an empty id, text that is empty or only spaces, a call off the GUI
     * thread, or an extension that is stopping. */
    virtual bool setStatusBarItem(const QString &id, const QString &text,
                                  const QString &toolTip = {}) = 0;
    /** @brief Take away one of this extension's items.
     * @param[in] id The identity given to setStatusBarItem().
     * @return True when this extension showed an item with that id and it was removed. */
    virtual bool removeStatusBarItem(const QString &id) = 0;
};
}

Q_DECLARE_INTERFACE(OpenSWMM::Sdk::IStatusBarItems, OPENSWMM_STATUS_BAR_ITEMS_IID)
