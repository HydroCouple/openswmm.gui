/**
 * @file      mdiworkspacechrome.cpp
 * @brief     Correct QMdiArea's stale initial backdrop, and make the welcome tab paint one of its
 *            own.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/mdiworkspacechrome.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"

#include <QAction>
#include <QChildEvent>
#include <QKeySequence>
#include <QMdiArea>
#include <QTabBar>
#include <QMdiSubWindow>
#include <QDir>
#include <QObject>
#include <QVariant>
#include <QWidget>

namespace openswmmvis::ui
{

namespace
{

/** @brief Take QKeySequence::Close off @p sub's own Close action (from its system menu). */
void releaseCloseShortcut(QMdiSubWindow *sub)
{
    const auto keys = QKeySequence::keyBindings(QKeySequence::Close);
    for (QAction *action : sub->actions())
        if (!keys.isEmpty() && action->shortcuts() == keys)
            action->setShortcuts({});
}

/** @brief Releases the Close key of each sub-window the watched viewport receives or polishes. */
class CloseShortcutRelease final : public QObject
{
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() == QEvent::ChildAdded || event->type() == QEvent::ChildPolished)
            if (auto *sub =
                    qobject_cast<QMdiSubWindow *>(static_cast<QChildEvent *>(event)->child()))
                releaseCloseShortcut(sub);
        return QObject::eventFilter(watched, event);
    }
};

} // namespace

void installMdiWorkspaceChrome(QMdiArea *area, QWidget *welcome)
{
    // DO NOT REMOVE. This looks like dead styling — it is not, and it has
    // been reverted once already. The welcome tab must paint its own
    // background: what it lets show through is not just the backdrop but
    // every sub-window Qt left restored in the viewport below it (TabbedView
    // never hides the outgoing one, qmdiarea.cpp:685). Drop this and a model
    // tab reappears as a detached 200x150 framed window over the welcome
    // screen after welcome -> model -> welcome. QPalette::Window is already
    // surfaceWindow, so this changes what is *covered*, not how the welcome
    // looks — which is exactly why deleting it looks safe and is not.
    //
    // Guarded by test_mdi_tab_maximize's restoredModelCannotShowThroughTheWelcome.
    // Note visibleStrays() there CANNOT catch this: it measures z-order only,
    // and the model is correctly z-ordered underneath a cover that does not
    // paint. See mdiworkspacechrome.h for the full mechanism.
    if (welcome)
        welcome->setAutoFillBackground(true);

    if (!area)
        return;

    // Document tabs keep their own width, left-aligned over the map (interface modernization
    // spec §3, Document tabs); QTabBar stretches them across the area by default.
    if (auto *tabBar = area->findChild<QTabBar *>())
        tabBar->setExpanding(false);

    // Tabbed QMdiArea only covers inactive subwindows; their contents stay
    // visible and remain eligible for fallback focus when dock pages change.
    // Hide the contents and exclude the wrapper itself from focus traversal.
    // Focusing either one activates that document in QMdiSubWindow. Retain
    // the tabs and Qt's activation machinery; never show a closed wrapper.
    QObject::connect(area, &QMdiArea::subWindowActivated, area, [area](QMdiSubWindow *active) {
        if (!active || active->isHidden() || area->viewMode() != QMdiArea::TabbedView)
            return;
        const auto subs = area->subWindowList();
        for (auto *sub : subs) {
            constexpr auto policyProperty = "openswmmvisMdiFocusPolicy";
            if (!sub->property(policyProperty).isValid())
                sub->setProperty(policyProperty, int(sub->focusPolicy()));
            sub->setFocusPolicy(sub == active
                                    ? Qt::FocusPolicy(sub->property(policyProperty).toInt())
                                    : Qt::NoFocus);
        }
        for (auto *sub : subs)
            if (auto *content = sub->widget())
                content->setVisible(sub == active);
    });

    // Backdrop follows the theme. setBackground() is what QMdiArea's
    // paintEvent fills the viewport with; re-running it on themeChanged
    // covers the Preferences → Appearance switch as well as the initial
    // apply() (which lands after the SWMMVis ctor has already run).
    //
    // Read the token, NOT area->palette(): QApplication::setPalette only
    // updates qApp's palette synchronously and *posts* the
    // ApplicationPaletteChange to widgets (qapplication.cpp:1750-1759), so
    // inside this handler the widget palette still holds the outgoing
    // scheme. Same approach as profileplotwidget.cpp.
    const auto syncBackdrop = [area] {
        area->setBackground(ThemeManager::instance()->colors().surfaceWindow);
    };
    syncBackdrop();
    QObject::connect(ThemeManager::instance(), &ThemeManager::themeChanged, area, syncBackdrop);
}

void refreshSubWindowTabToolTips(QMdiArea *area,
                                 const std::function<QString(QMdiSubWindow *)> &pathFor)
{
    if (!area)
        return;
    auto *tabBar = area->findChild<QTabBar *>();
    if (!tabBar)
        return;

    const QList<QMdiSubWindow *> subs = area->subWindowList();
    for (int i = 0; i < subs.size() && i < tabBar->count(); ++i) {
        QMdiSubWindow *sub = subs.at(i);
        QString tip = pathFor ? QDir::toNativeSeparators(pathFor(sub)) : QString();
        if (tip.isEmpty())
            tip = sub->windowTitle();
        tabBar->setTabToolTip(i, tip);
    }
}

void removeSubWindowTabCloseButton(QMdiArea *area, QMdiSubWindow *sub)
{
    auto *tabBar = area && sub ? area->findChild<QTabBar *>() : nullptr;
    const int index = tabBar ? int(area->subWindowList().indexOf(sub)) : -1;
    if (index < 0 || index >= tabBar->count())
        return;
    for (const auto side : {QTabBar::LeftSide, QTabBar::RightSide})
        if (QWidget *button = tabBar->tabButton(index, side)) {
            tabBar->setTabButton(index, side, nullptr);
            button->deleteLater();
        }
}

void releaseSubWindowCloseShortcuts(QMdiArea *area)
{
    if (!area)
        return;
    for (auto *sub : area->subWindowList())
        releaseCloseShortcut(sub);
    area->viewport()->installEventFilter(new CloseShortcutRelease(area));
}

} // namespace openswmmvis::ui
