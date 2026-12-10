/**
 * @file extension.cpp
 * @brief Installed-SDK example: network settings for a child process.
 * @details One ribbon command asks IProcessNetworkSettings how a child process should reach a
 * package index and prints the environment it would give that process to Output. Hosts without
 * the capability leave the process environment unchanged.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include <sdk/ExtensionHost.hpp>
#include <sdk/IGuiExtension.hpp>
#include <sdk/INetworkPolicy.hpp>
#include <sdk/IProcessNetworkSettings.hpp>

#include <QAction>
#include <QProcessEnvironment>
#include <QUrl>

using namespace OpenSWMM::Sdk;

/** @brief The environment for a child process that will contact url. */
static QProcessEnvironment childEnvironment(ExtensionHost *host, const QUrl &url, QString *note)
{
    auto environment = QProcessEnvironment::systemEnvironment();
    auto *process = qobject_cast<IProcessNetworkSettings *>(host->lifetime());
    if (!process) {
        *note = QObject::tr("This SWMMVis has no IProcessNetworkSettings; the child process uses "
                            "the environment SWMMVis started with.");
        return environment;
    }
    const auto settings = process->processNetworkSettings(url);
    if (settings.offline || !host->network()->allowed(url))
        environment.insert("PIP_NO_INDEX", "1");
    if (settings.proxy.startsWith("socks5://")) {
        environment.insert("ALL_PROXY", settings.proxy);
    } else if (!settings.proxy.isEmpty()) {
        environment.insert("HTTP_PROXY", settings.proxy);
        environment.insert("HTTPS_PROXY", settings.proxy);
    }
    *note = QObject::tr("offline: %1; proxy: %2")
                .arg(settings.offline ? "yes" : "no",
                     settings.proxy.isEmpty() ? QObject::tr("direct") : settings.proxy);
    return environment;
}

/** @brief Installed-SDK plugin printing a child process's network environment. */
class ProcessExample final : public QObject, public IGuiExtension
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID OPENSWMM_GUI_EXTENSION_IID FILE "plugin.json")
    Q_INTERFACES(OpenSWMM::Sdk::IGuiExtension)
public:
    ExtensionInfo info() const override
    {
        return {"org.openswmm.process-example",
                "Child process network example",
                "Network settings for a child process",
                "1.0.0",
                "OpenSWMM",
                {},
                "GPL-3.0-or-later",
                {}};
    }
    bool initialize(ExtensionHost *host, QString *) override
    {
        auto *action = new QAction(tr("Child Process Network"), host->lifetime());
        connect(action, &QAction::triggered, host->lifetime(), [host]() {
            const QUrl index("https://pypi.org/simple/");
            QString note;
            const auto environment = childEnvironment(host, index, &note);
            host->console()->append(
                "info", tr("A child process reaching %1: %2").arg(index.toString(), note));
            for (const auto &name : {"PIP_NO_INDEX", "HTTP_PROXY", "HTTPS_PROXY", "ALL_PROXY"})
                if (environment.contains(name))
                    host->console()->append("info",
                                            QString("%1=%2").arg(name, environment.value(name)));
        });
        const RibbonTabSpec tab{"process", tr("Process"), false, {{tr("Network"), {"network"}}}};
        return host->ui()->registerAction("network", action) && host->ui()->registerRibbonTab(tab);
    }
    void shutdown() override {}
    QStringList contributions() const override { return {"ribbon"}; }
};
#include "extension.moc"
