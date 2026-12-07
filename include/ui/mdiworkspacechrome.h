#ifndef MDIWORKSPACECHROME_H
#define MDIWORKSPACECHROME_H

/**
 * @file      mdiworkspacechrome.h
 * @brief     Correct QMdiArea's stale initial backdrop, and make the welcome tab paint one of its
 *            own.
 *
 * Correct QMdiArea's stale initial backdrop, and make the welcome tab paint
 * one of its own. Extracted from SWMMVis so
 * tests/gui/test_mdi_tab_maximize.cpp can drive the real code against a
 * bare QMdiArea instead of restating the logic.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include <QString>

#include <functional>

class QMdiArea;
class QMdiSubWindow;
class QWidget;

namespace openswmmvis::ui
{

/*!
 * \brief Make \a area's backdrop track the theme and give \a welcome an
 *        opaque background of its own.
 *
 * Backdrop: QMdiArea snapshots palette(QPalette::Dark) once in its
 * constructor and has no PaletteChange handling, so a theme installed
 * after construction — as ThemeManager is, SWMMVis being built first —
 * leaves the workspace painted in the pre-theme brush.
 *
 * Welcome: uic emits welcomeWidget as a bare QWidget, so it has no
 * autoFillBackground and paints nothing behind its own children. That is
 * why the backdrop showed through the whole welcome tab — and the backdrop
 * is not the only thing below it. In TabbedView QMdiArea never *hides* the
 * outgoing sub-window; _q_deactivateAllWindows merely showNormal()s it
 * (qmdiarea.cpp:685) and relies on the incoming maximized window to cover
 * the viewport. So after welcome → model → welcome the model sub-window is
 * still sitting in the viewport as a 200x150 framed child, and a
 * transparent welcome on top of it is not a cover: the user sees a
 * detached, undocked model window painted over the welcome screen.
 *
 * setAutoFillBackground() fills with QPalette::Window, which ThemeManager
 * sets to surfaceWindow (thememanager.cpp:87) — the same token the backdrop
 * uses, so the welcome looks unchanged — and it is re-read at every paint,
 * so the Appearance switch needs no extra hook here.
 *
 * In TabbedView, keep only the selected subwindow's content visible. Qt keeps
 * covered subwindows visible, which otherwise exposes their controls to the
 * main window's fallback focus traversal during dock-tab changes. Inactive
 * wrappers also receive NoFocus, restoring their original policy on activation.
 * Document tabs remain intact; selecting a tab reveals its content.
 * Null activation and explicitly hidden wrappers do not reveal closed tabs.
 *
 * Safe to call once per area; a null \a area skips backdrop setup; a null \a welcome skips its background setup.
 * @param[in,out] area Optional MDI area whose backdrop is set from the current theme and subscribed for later theme changes.
 * @param[in,out] welcome Optional widget whose autoFillBackground is enabled independently of area.
 * @note Does not transfer ownership. Repeated calls add repeated theme connections; intended once per area on the GUI thread.
 */
void installMdiWorkspaceChrome(QMdiArea *area, QWidget *welcome = nullptr);

/*!
 * \brief Give every tab in \a area a tooltip naming its document in full.
 *
 * A tab is labeled with the model's BASE NAME, so two models of the same
 * name opened from different folders are indistinguishable on the tab bar.
 * \a pathFor supplies the full path for a sub-window; an empty return (an
 * untitled project, the welcome tab) falls back to the tab's own title, so
 * the tooltip is never present-but-blank.
 *
 * Two QMdiArea facts this relies on, both pinned by
 * tests/gui/test_mdi_tab_tooltips.cpp:
 *
 *   * QMdiArea never sets a tab tooltip itself. Its event filter handles
 *     WindowTitleChange and ModifiedChange by calling setTabText, and
 *     WindowIconChange by calling setTabIcon (qmdiarea.cpp:2646-2654) —
 *     nothing touches the tooltip, so what we set here is not overwritten
 *     when a title changes or a document goes dirty.
 *   * Tab index == position in subWindowList(), the same rule
 *     setSubWindowTabVisible() depends on. Closing a tab shifts every later
 *     index, so callers must re-run this after a sub-window is removed.
 *
 * A null \a area, or an area with no tab bar, is a no-op.
 * @param[in,out] area Optional tabbed MDI area; null/no QTabBar is ignored.
 * @param[in] pathFor Optional callback receiving each borrowed subwindow and returning its document path. Empty/missing callback result falls back to windowTitle().
 * @note Uses native path separators and parallel subWindowList/tab order up to the shorter count. Reinvoke after insertion/removal; no subscriptions are installed.
 */
void refreshSubWindowTabToolTips(QMdiArea *area,
                                 const std::function<QString(QMdiSubWindow *)> &pathFor);

/*!
 * \brief Take the close button off \a sub's tab, so the tab bar cannot close it.
 *
 * The button is deleted from both sides of the tab. QTabBar moves a tab's buttons with the tab
 * and adds close buttons only to new tabs, or to all tabs when tabsClosable is switched on, so the
 * tab stays without one. The tab's right-click menu (the sub-window's system menu) still offers
 * Close.
 * @param[in,out] area Optional tabbed MDI area; null, or an area with no QTabBar, is a no-op.
 * @param[in] sub Optional sub-window of \a area; one not in the area is a no-op.
 * @note Tab index is the position in subWindowList(), as setSubWindowTabVisible() assumes.
 */
void removeSubWindowTabCloseButton(QMdiArea *area, QMdiSubWindow *sub);

/*!
 * \brief Leave the platform's Close key (QKeySequence::Close) to the application: take it off
 *        each sub-window's own Close action in \a area, now and for every sub-window added later.
 *
 * Each QMdiSubWindow adds its system menu's actions to itself, and Close is bound to
 * QKeySequence::Close (qmdisubwindow.cpp, createSystemMenu). In TabbedView every tab's sub-window
 * stays visible, so with two tabs open, or one tab and an application action on the same key,
 * the key is ambiguous and closes nothing. A sub-window added later is caught when the area's
 * viewport receives it (ChildAdded, for one constructed elsewhere) or polishes it (ChildPolished,
 * for one QMdiArea constructs there).
 * @param[in,out] area Optional MDI area; null is a no-op. The filter is parented to \a area.
 * @note Call once per area, on the GUI thread.
 */
void releaseSubWindowCloseShortcuts(QMdiArea *area);

} // namespace openswmmvis::ui

#endif // MDIWORKSPACECHROME_H
