/**
 * @file      groundwaterundo.h
 * @brief     One applied groundwater edit on the map's undo stack.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_UI_PANELS_GROUNDWATERUNDO_H
#define OPENSWMMVIS_UI_PANELS_GROUNDWATERUNDO_H

#include "layers/swmm2dmeshlayer.h"
#include "layers/swmmmodellayer.h"
#include <QApplication>
#include <QMessageBox>
#include <QPointer>
#include <QUndoCommand>
#include <functional>
#include <utility>

namespace openswmmvis::ui
{
/*! Already applied when pushed. Each step returns why it failed, or nothing; it is not run once
 *  the engine or the mesh it was made for has changed. */
class GroundwaterUndo final : public QObject, public QUndoCommand
{
public:
    using Step = std::function<QString()>;
    GroundwaterUndo(SWMMModelLayer *model, SWMM2DMeshLayer *mesh, const QString &text, Step redo,
                    Step undo)
        : m_model(model), m_mesh(mesh), m_engine(model->engine()), m_geometry(mesh->geomRevision()),
          m_redo(std::move(redo)), m_undo(std::move(undo))
    {
        setText(text);
        connect(model, &SWMMModelLayer::engineAboutToClose, this, [this] { m_engine = nullptr; });
    }
    void undo() override { install(m_undo); }
    void redo() override
    {
        if (!std::exchange(m_first, false))
            install(m_redo);
    }

private:
    void install(const Step &step)
    {
        const bool same = m_engine && m_model && m_mesh && m_model->engine() == m_engine &&
                          m_mesh->geomRevision() == m_geometry;
        const QString error =
            same ? step()
                 : QCoreApplication::translate("GroundwaterUndo",
                                               "The model or mesh changed after this edit.");
        if (!error.isEmpty()) {
            setObsolete(true);
            QMessageBox::warning(QApplication::activeWindow(),
                                 QCoreApplication::translate("GroundwaterUndo", "Groundwater"),
                                 error);
            return;
        }
        m_mesh->refreshGroundwaterMarkers();
        m_model->markEdited();
    }
    QPointer<SWMMModelLayer> m_model;
    QPointer<SWMM2DMeshLayer> m_mesh;
    SWMM_Engine m_engine;
    quint64 m_geometry;
    Step m_redo, m_undo;
    bool m_first = true;
};
} // namespace openswmmvis::ui
#endif
