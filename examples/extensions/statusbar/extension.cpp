/**
 * @file extension.cpp
 * @brief Installed-SDK example: keep a line of text in the application's status bar.
 * @details Count shows or updates one status bar item with IStatusBarItems; Clear removes it.
 * Hosts without the capability say so in Output.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include <sdk/ExtensionHost.hpp>
#include <sdk/IGuiExtension.hpp>
#include <sdk/IStatusBarItems.hpp>

#include <QAction>
#include <QTime>

using namespace OpenSWMM::Sdk;

/** @brief Installed-SDK plugin showing, updating and removing one status bar item. */
class StatusBarExample final : public QObject, public IGuiExtension
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID OPENSWMM_GUI_EXTENSION_IID FILE "plugin.json")
    Q_INTERFACES(OpenSWMM::Sdk::IGuiExtension)
public:
    ExtensionInfo info() const override
    {
        return {"org.openswmm.statusbar-example",
                "Status bar example",
                "Keep a line of text in the status bar",
                "1.0.0",
                "OpenSWMM",
                {},
                "GPL-3.0-or-later",
                {}};
    }
    bool initialize(ExtensionHost *host, QString *) override
    {
        auto *items = qobject_cast<IStatusBarItems *>(host->lifetime());
        auto *count = new QAction(tr("Count"), host->lifetime());
        connect(count, &QAction::triggered, host->lifetime(), [this, host, items]() {
            if (!items) {
                host->console()->append("warning", tr("This SWMMVis has no IStatusBarItems "
                                                      "(SDK 1.13)."));
                return;
            }
            // The same id updates the one item in place.
            items->setStatusBarItem(
                "count", tr("Counted %1").arg(++mCount),
                tr("Last counted at %1").arg(QTime::currentTime().toString("HH:mm:ss")));
        });
        auto *clear = new QAction(tr("Clear"), host->lifetime());
        connect(clear, &QAction::triggered, host->lifetime(), [this, items]() {
            if (items && items->removeStatusBarItem("count"))
                mCount = 0;
        });
        const RibbonTabSpec tab{
            "statusbar", tr("Status Bar"), false, {{tr("Status bar"), {"count", "clear"}}}};
        return host->ui()->registerAction("count", count) &&
               host->ui()->registerAction("clear", clear) && host->ui()->registerRibbonTab(tab);
    }
    void shutdown() override {}
    QStringList contributions() const override { return {"ribbon"}; }

private:
    int mCount = 0; ///< Counts since the item was last shown.
};
#include "extension.moc"
