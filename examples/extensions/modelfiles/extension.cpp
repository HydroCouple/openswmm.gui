/**
 * @file extension.cpp
 * @brief Installed-SDK example: open a model file in the running application.
 * @details One ribbon command picks a file and opens it with IModelFiles, as File > Open would,
 * and writes the outcome to Output: opening, or the reason it was refused. Hosts without the
 * capability say so.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include <sdk/ExtensionHost.hpp>
#include <sdk/IGuiExtension.hpp>
#include <sdk/IModelFiles.hpp>

#include <QAction>
#include <QFileDialog>

using namespace OpenSWMM::Sdk;

/** @brief Installed-SDK plugin opening a chosen model file in this application. */
class ModelFilesExample final : public QObject, public IGuiExtension
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID OPENSWMM_GUI_EXTENSION_IID FILE "plugin.json")
    Q_INTERFACES(OpenSWMM::Sdk::IGuiExtension)
public:
    ExtensionInfo info() const override
    {
        return {"org.openswmm.modelfiles-example",
                "Model files example",
                "Open a model file in this application",
                "1.0.0",
                "OpenSWMM",
                {},
                "GPL-3.0-or-later",
                {}};
    }
    bool initialize(ExtensionHost *host, QString *) override
    {
        auto *action = new QAction(tr("Open Model File"), host->lifetime());
        connect(action, &QAction::triggered, host->lifetime(), [host]() {
            auto *files = qobject_cast<IModelFiles *>(host->lifetime());
            if (!files) {
                host->console()->append("warning", tr("This SWMMVis has no IModelFiles (SDK "
                                                      "1.13); use File > Open instead."));
                return;
            }
            // All files too, so a refusal and its reason can be seen.
            const auto path = QFileDialog::getOpenFileName(
                host->ui()->mainWindow(), tr("Open Model File"), {},
                tr("Models and projects (*.inp *.oswp);;All files (*)"));
            if (path.isEmpty())
                return;
            QString error;
            if (files->openModelFile(path, &error))
                host->console()->append("info", tr("Opening %1").arg(path));
            else
                host->console()->append("warning", tr("Not opened: %1").arg(error));
        });
        const RibbonTabSpec tab{"modelfiles", tr("Model Files"), false, {{tr("Open"), {"open"}}}};
        return host->ui()->registerAction("open", action) && host->ui()->registerRibbonTab(tab);
    }
    void shutdown() override {}
    QStringList contributions() const override { return {"ribbon"}; }
};
#include "extension.moc"
