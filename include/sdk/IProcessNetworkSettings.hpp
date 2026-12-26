/**
 * @file IProcessNetworkSettings.hpp
 * @brief Network settings for a child process an extension starts, as plain values.
 * @details Optional SDK 1.13 capability, discovered with qobject_cast on ExtensionHost::lifetime().
 * A child process, such as a package installer, sees neither the user's offline switch nor the
 * proxy the application's own requests use. This capability gives both for one URL so the
 * extension can build the child's environment, for example `HTTPS_PROXY`. Whether the URL itself
 * may be contacted stays INetworkPolicy::allowed(). Existing vtables are unchanged.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once
#include <QObject>
#include <QString>
#include <QUrl>

/** @brief Frozen Qt identity for child-process network settings. */
#define OPENSWMM_PROCESS_NETWORK_SETTINGS_IID                                                      \
    "io.opensimulator.openswmm.IProcessNetworkSettings/1.0"

namespace OpenSWMM::Sdk
{
/** @brief How a child process should reach one URL. */
struct ProcessNetworkSettings {
    /** @brief True when the user set SWMMVis to work offline: the child must not use the network. */
    bool offline = false;
    /** @brief The proxy the application's own requests to the URL use, as `http://host:port` or
     * `socks5://host:port`; empty for a direct connection or another kind of proxy. Never holds
     * credentials. */
    QString proxy;
};

/** @brief Frozen optional capability giving network settings for child processes. */
class IProcessNetworkSettings
{
public:
    /** @brief Destroy an implementation; consumers borrow the host-owned capability. */
    virtual ~IProcessNetworkSettings() = default;
    /** @brief Network settings for a child process that will contact url; GUI thread only.
     * @param[in] url The address the child will contact, such as a package index.
     * @return Owning plain values, read now: the offline switch and the proxy for url. */
    virtual ProcessNetworkSettings processNetworkSettings(const QUrl &url) const = 0;
};
}
Q_DECLARE_INTERFACE(OpenSWMM::Sdk::IProcessNetworkSettings, OPENSWMM_PROCESS_NETWORK_SETTINGS_IID)
