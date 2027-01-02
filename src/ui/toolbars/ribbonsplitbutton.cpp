/**
 * @file      ribbonsplitbutton.cpp
 * @brief     UI redesign iteration 2 (R2/R4) — a last-used split button for a family of related
 *            actions (Select ▾, Add Node ▾, Import ▾, …).
 *
 * UI redesign iteration 2 (R2/R4) — last-used split button
 * implementation. See ribbonsplitbutton.h for the design contract.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/toolbars/ribbonsplitbutton.h"

#include <QAction>
#include <QEvent>
#include <QMenu>
#include <QSettings>

#include <utility>

namespace
{

const char kSettingsGroup[] = "SWMMVis::Ribbon";

/**
 * @param[in] familyId Unescaped family identity suffix.
 * @return LastUsed/ plus raw identity, including empty/slashes; caller uses within SWMMVis::Ribbon
 *   settings group. No settings access/mutation here.
 */
QString lastUsedKey(const QString &familyId)
{
    return QStringLiteral("LastUsed/") + familyId;
}

} // namespace

namespace openswmmvis::ui
{

RibbonSplitButton::RibbonSplitButton(const QString &familyId, const QList<QAction *> &members,
                                     QWidget *parent)
    : QToolButton(parent), mFamilyId(familyId), mMembers(members)
{
    setAutoRaise(true);
    setPopupMode(QToolButton::MenuButtonPopup);

    auto *menu = new QMenu(this);
    for (QAction *member : std::as_const(mMembers)) {
        menu->addAction(member);
        connect(member, &QAction::triggered, this, [this, member]() { promote(member); });
        // A member turned on by any path, the map's tool sync included: that sync blocks the
        // action's signals, so toggled() never comes, but the action's own ActionChanged
        // event still does (eventFilter).
        member->installEventFilter(this);
    }
    setMenu(menu);

    restoreLastUsed();
}

void RibbonSplitButton::restoreLastUsed()
{
    if (mMembers.isEmpty())
        return;

    QSettings settings;
    settings.beginGroup(QLatin1String(kSettingsGroup));
    const QString name = settings.value(lastUsedKey(mFamilyId)).toString();
    settings.endGroup();

    QAction *face = mMembers.first();
    // A member that is on (the map's current tool) is the face, whatever was used last.
    for (QAction *member : std::as_const(mMembers))
        if (member->isChecked()) {
            setDefaultAction(member);
            return;
        }
    if (!name.isEmpty()) {
        for (QAction *member : std::as_const(mMembers)) {
            if (member->objectName() == name) {
                face = member;
                break;
            }
        }
    }
    setDefaultAction(face);
}

bool RibbonSplitButton::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::ActionChanged) {
        auto *member = qobject_cast<QAction *>(watched);
        if (member && member != defaultAction() && member->isChecked() && mMembers.contains(member))
            promote(member);
    }
    return QToolButton::eventFilter(watched, event);
}

void RibbonSplitButton::promote(QAction *member)
{
    if (defaultAction() != member)
        setDefaultAction(member);

    QSettings settings;
    settings.beginGroup(QLatin1String(kSettingsGroup));
    settings.setValue(lastUsedKey(mFamilyId), member->objectName());
    settings.endGroup();
}

} // namespace openswmmvis::ui
