// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QDockWidget>
#include <QHash>
#include <QPointer>

class QLabel;
class QStackedWidget;
class SWMMVisProjectWindow;

namespace openswmmvis::particles
{
class ParticleTracePanel;

/*! \brief The Particle Tracer dock: one ParticleTracePanel per project window, the active
 *  project's shown, a placeholder when no project is open.
 *
 *  A panel is made the first time its project is shown here (or asked for with panelFor) and
 *  lives until its project window is destroyed, so a project's release geometry and settings
 *  survive tab switches and the dock being hidden. Hiding the dock ends a drawing in progress.
 */
class ParticleTraceDock final : public QDockWidget
{
    Q_OBJECT
public:
    explicit ParticleTraceDock(QWidget *parent = nullptr);

    /*! Show \p project's panel, made if needed while the dock is visible; null shows the
     *  placeholder. */
    void setProject(SWMMVisProjectWindow *project);
    [[nodiscard]] SWMMVisProjectWindow *project() const { return m_project; }
    /*! \p project's panel; made now when \p create, else null when none exists yet. */
    ParticleTracePanel *panelFor(SWMMVisProjectWindow *project, bool create = true);
    /*! The panel shown, null for the placeholder. */
    [[nodiscard]] ParticleTracePanel *currentPanel() const;

signals:
    /*! A project's panel was made: the host wires its controller's progress and messages. */
    void panelCreated(openswmmvis::particles::ParticleTracePanel *panel);

private:
    void sync();

    QStackedWidget *m_stack = nullptr;
    QLabel *m_placeholder = nullptr;
    QPointer<SWMMVisProjectWindow> m_project;
    QHash<SWMMVisProjectWindow *, ParticleTracePanel *> m_panels;
};

} // namespace openswmmvis::particles
