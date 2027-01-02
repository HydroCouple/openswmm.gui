/**
 * @file IModelFiles.hpp
 * @brief Open a model or project file in the running application, as File > Open does.
 * @details Optional SDK 1.13 capability, discovered with qobject_cast on ExtensionHost::lifetime().
 * An extension that lists files, such as a folder browser, can open a model file in this
 * application instead of starting another program. The file opens as if the user had chosen it
 * with File > Open: a model that is already open is brought to the front, and the usual load
 * messages go to the Message Log. Loading finishes after the call returns; the model then appears
 * through IModelEvents. Existing vtables are unchanged.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once
#include <QObject>
#include <QString>

/** @brief Frozen Qt identity for opening model files. */
#define OPENSWMM_MODEL_FILES_IID "io.opensimulator.openswmm.IModelFiles/1.0"

namespace OpenSWMM::Sdk
{
/** @brief Frozen optional capability that opens model and project files; GUI thread. */
class IModelFiles
{
public:
    /** @brief Destroy an implementation; extensions borrow the host-owned capability. */
    virtual ~IModelFiles() = default;
    /** @brief Open a model or project file in this application.
     * @param[in] path An existing file the application opens with File > Open: a model input
     * (such as `.inp`) or a project (`.oswp`).
     * @param[out] error Optional refusal reason: an empty path, a path that is not an existing
     * file, a file the application does not open as a model or project, a call off the GUI
     * thread, or an extension that is stopping.
     * @return True when the file is opening, or is already open and was brought to the front.
     * A load that fails later is reported in the Message Log, as for File > Open. */
    virtual bool openModelFile(const QString &path, QString *error = nullptr) = 0;
};
}

Q_DECLARE_INTERFACE(OpenSWMM::Sdk::IModelFiles, OPENSWMM_MODEL_FILES_IID)
