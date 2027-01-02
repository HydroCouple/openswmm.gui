#ifndef COMMANDPALETTELAUNCHER_H
#define COMMANDPALETTELAUNCHER_H

/**
 * @file      commandpalettelauncher.h
 * @brief     Interface modernization V2b — the tab strip's face for the command palette: a search
 *            field reading "Search commands" with the shortcut in a key cap.
 *
 * Interface modernization V2b (workplans/UI_MODERNIZATION_DESIGN_SPEC_2026-12-05.md §3, Tab
 * strip). The same action as before, a wider face: the button is bound to the action with
 * setDefaultAction, so clicking, the enabled state, the tooltip and the accessible name follow
 * the action; only the painting differs.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include <QToolButton>

namespace openswmmvis::ui
{

/*! 250 x 28 field: raised surface, hairline (control border on hover, focus ring with keyboard
 *  focus), radius 8, the action's icon, "Search commands" in hint text and the action's shortcut
 *  in an outlined key cap on the right. Colors are read from ThemeManager at paint time. */
class CommandPaletteLauncher final : public QToolButton
{
    Q_OBJECT

public:
    /*! @param[in] action Borrowed command-palette action the face triggers; must outlive the face.
     *  @param[in] parent Optional owner (the tab strip). */
    explicit CommandPaletteLauncher(QAction *action, QWidget *parent = nullptr);

    /*! @return 250 x 28 (spec §3). */
    QSize sizeHint() const override;
    /*! @return The size hint: the field does not shrink. */
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    /*! Paints the field, glyph, placeholder text and key cap from the current tokens. */
    void paintEvent(QPaintEvent *event) override;
};

} // namespace openswmmvis::ui

#endif // COMMANDPALETTELAUNCHER_H
