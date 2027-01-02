// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/panels/particletracedock.h"
#include "swmmvisprojectwindow.h"
#include "ui/panels/particletracepanel.h"
#include <QLabel>
#include <QScrollArea>
#include <QStackedWidget>

namespace openswmmvis::particles
{

ParticleTraceDock::ParticleTraceDock(QWidget *parent) : QDockWidget(tr("Particle Tracking"), parent)
{
    setObjectName(QStringLiteral("dockWidgetParticleTracer"));
    setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    m_stack = new QStackedWidget;
    m_placeholder = new QLabel(tr("Open a project with 2D results to release particles."));
    m_placeholder->setObjectName(QStringLiteral("particleTracePlaceholder"));
    m_placeholder->setAlignment(Qt::AlignCenter);
    m_placeholder->setWordWrap(true);
    m_stack->addWidget(m_placeholder);
    // The panel is a tall form: it scrolls when the dock is shorter.
    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(m_stack);
    setWidget(scroll);
    connect(this, &QDockWidget::visibilityChanged, this, [this](bool visible) {
        if (visible) {
            sync();
        } else if (auto *panel = currentPanel()) {
            panel->endDrawing(); // the map is not the panel's while it cannot be seen
        }
    });
}

void ParticleTraceDock::setProject(SWMMVisProjectWindow *project)
{
    m_project = project;
    sync();
}

ParticleTracePanel *ParticleTraceDock::panelFor(SWMMVisProjectWindow *project, bool create)
{
    if (!project)
        return nullptr;
    if (auto *panel = m_panels.value(project))
        return panel;
    if (!create)
        return nullptr;
    auto *panel = new ParticleTracePanel(project);
    m_panels.insert(project, panel);
    m_stack->addWidget(panel);
    // The window deletes its canvas before this runs: the panel's guarded pointers are null.
    connect(project, &QObject::destroyed, this, [this, project] {
        if (auto *gone = m_panels.take(project)) {
            m_stack->removeWidget(gone);
            delete gone;
        }
        if (m_project == nullptr)
            sync();
    });
    emit panelCreated(panel);
    return panel;
}

ParticleTracePanel *ParticleTraceDock::currentPanel() const
{
    return qobject_cast<ParticleTracePanel *>(m_stack->currentWidget());
}

void ParticleTraceDock::sync()
{
    ParticleTracePanel *panel = m_project ? panelFor(m_project, isVisible()) : nullptr;
    m_stack->setCurrentWidget(panel ? static_cast<QWidget *>(panel) : m_placeholder);
}

} // namespace openswmmvis::particles
