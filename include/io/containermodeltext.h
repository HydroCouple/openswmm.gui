// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file      containermodeltext.h
 * @brief     The .inp text of a GeoPackage or HDF5 model, for readers that scan model text.
 */
#pragma once

#include "io/engineinputplugin.h"

#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_model.h>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMutex>
#include <QStringList>
#include <QTemporaryDir>

#include <memory>

namespace openswmmvis
{

/**
 * @brief Give the .inp text of a GeoPackage or HDF5 model.
 *
 * Readers that scan model text (the mesh reader, the run-file scans) cannot read a container.
 * The engine opens the container and writes the same model as .inp text, with its 2D mesh
 * inline. Path tokens are written relative to the container's folder, so resolve them against
 * that folder, not the text file's. Every file the write produces goes to a temporary folder
 * that lives as long as the process, never beside the container. One text is kept per
 * container, and it is written again when the container's size or modification time changes.
 *
 * @param[in] model Model path. A path that is not a container is returned unchanged.
 * @param[out] error Optional reason the container could not be opened or written.
 * @return The text's path, @p model itself when it is not a container, or empty on failure.
 * @note Thread-safe: one conversion runs at a time. Opening the container restores its input
 * files to <file>.resources/inputs/, as every open does.
 */
inline QString containerModelText(const QString &model, QString *error = nullptr)
{
    if (error)
        error->clear();
    const char *plugin = engineInputPluginFor(model);
    if (!plugin)
        return model;
    const QFileInfo info(model);
    const auto fail = [&](const QString &why) {
        if (error)
            *error = why;
        return QString();
    };
    if (!info.isFile())
        return fail(QStringLiteral("%1 is not a file.").arg(model));

    struct Text {
        QString version;
        QStringList files; // the .inp text first, then any files written beside it
    };
    static QMutex mutex;
    static QHash<QString, Text> texts;
    static QTemporaryDir folder(
        QDir::temp().filePath(QStringLiteral("openswmm-model-text-XXXXXX")));
    static int serial = 0;

    const QString key = info.absoluteFilePath();
    const QString version =
        QStringLiteral("%1:%2").arg(info.size()).arg(info.lastModified().toMSecsSinceEpoch());
    QMutexLocker lock(&mutex);
    const auto found = texts.constFind(key);
    if (found != texts.constEnd() && found->version == version &&
        QFileInfo::exists(found->files.first()))
        return found->files.first();
    if (!folder.isValid())
        return fail(QStringLiteral("Cannot create a folder for the text of %1: %2")
                        .arg(model, folder.errorString()));

    struct EngineDeleter {
        void operator()(void *engine) const
        {
            swmm_engine_close(engine);
            swmm_engine_destroy(engine);
        }
    };
    std::unique_ptr<void, EngineDeleter> engine(swmm_engine_create());
    if (!engine)
        return fail(QStringLiteral("Cannot create an engine to read %1.").arg(model));
    swmm_engine_set_lenient_open(engine.get(), 1);
    if (swmm_engine_open(engine.get(), key.toUtf8().constData(), nullptr, nullptr, plugin) != 0)
        return fail(QStringLiteral("Cannot open %1: %2")
                        .arg(model, QString::fromUtf8(swmm_get_last_error_msg(engine.get()))));
    // Inline, so the text carries the mesh itself and not a reference to a file never written.
    swmm_options_set_ext(engine.get(), "MESH_FILE", "");

    struct Mapping {
        QString prefix;
        QStringList files; // the model's text first
        QByteArray path;
    } mapping{QDir(folder.path()).filePath(QString::number(++serial)), {QString()}, {}};
    const auto mapOutput = [](void *data, const char *finalPath, int kind) -> const char * {
        auto &m = *static_cast<Mapping *>(data);
        // A copy of an input file the container restored (kind 3) is refused: the text then
        // names the container's own copy, which a run of the container reads.
        if (kind == 3)
            return nullptr;
        const QString name = kind == 0 // the model itself
                                 ? QStringLiteral("%1.inp").arg(m.prefix)
                                 : QStringLiteral("%1_%2_%3")
                                       .arg(m.prefix)
                                       .arg(m.files.size())
                                       .arg(QFileInfo(QString::fromUtf8(finalPath)).fileName());
        if (kind == 0)
            m.files.first() = name;
        else
            m.files.append(name);
        m.path = name.toUtf8();
        return m.path.constData();
    };
    // Written as if beside the container, so its tokens keep the container's folder as anchor.
    const QByteArray finalPath = (key + QStringLiteral(".inp")).toUtf8();
    const int rc =
        swmm_model_write_staged(engine.get(), finalPath.constData(), mapOutput, &mapping);
    if (rc != 0 || !QFileInfo(mapping.files.first()).isFile()) {
        for (const QString &file : mapping.files)
            if (!file.isEmpty())
                QFile::remove(file);
        return fail(QStringLiteral("Cannot write the text of %1: %2")
                        .arg(model, QString::fromUtf8(swmm_get_last_error_msg(engine.get()))));
    }
    if (found != texts.constEnd())
        for (const QString &file : found->files)
            QFile::remove(file);
    texts.insert(key, {version, mapping.files});
    return mapping.files.first();
}

} // namespace openswmmvis
