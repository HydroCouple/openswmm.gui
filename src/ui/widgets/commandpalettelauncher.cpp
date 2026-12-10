/**
 * @file      commandpalettelauncher.cpp
 * @brief     Interface modernization V2b — the tab strip's face for the command palette: a search
 *            field reading "Search commands" with the shortcut in a key cap.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/widgets/commandpalettelauncher.h"

#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"

#include <QAction>
#include <QFontDatabase>
#include <QPainter>

namespace openswmmvis::ui
{

CommandPaletteLauncher::CommandPaletteLauncher(QAction *action, QWidget *parent)
    : QToolButton(parent)
{
    setObjectName(QStringLiteral("commandPaletteLauncher"));
    setDefaultAction(action);
    setAutoRaise(true); // repaint on hover
    setCursor(Qt::PointingHandCursor);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

QSize CommandPaletteLauncher::sizeHint() const
{
    return QSize(250, 28);
}

void CommandPaletteLauncher::paintEvent(QPaintEvent *)
{
    const ThemeColors &c = ThemeManager::instance()->colors();
    const bool enabled = isEnabled();
    const auto muted = [enabled](QColor color) {
        if (!enabled)
            color.setAlphaF(0.42);
        return color;
    };

    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);

    // Field: radius 8, hairline; the control border on hover, the focus ring with keyboard focus.
    QPen edge(muted(underMouse() && enabled ? c.controlBorder : c.border), 1);
    if (hasFocus())
        edge = QPen(c.focusRing, ThemeManager::instance()->highContrast() ? 3 : 2);
    p.setPen(edge);
    p.setBrush(c.surfaceRaised);
    const qreal inset = edge.widthF() / 2.0;
    p.drawRoundedRect(QRectF(rect()).adjusted(inset, inset, -inset, -inset), 8, 8);

    // Glyph, then the placeholder text, 10 px from the left edge.
    constexpr int kGlyph = 16;
    int x = 10;
    if (QAction *action = defaultAction(); action && !action->icon().isNull()) {
        action->icon().paint(&p, QRect(x, (height() - kGlyph) / 2, kGlyph, kGlyph), Qt::AlignCenter,
                             enabled ? QIcon::Normal : QIcon::Disabled);
        x += kGlyph + 8;
    }

    // Key cap on the right: the shortcut in the fixed-width font at the caption size.
    int right = width() - 6;
    const QString shortcut =
        defaultAction() ? defaultAction()->shortcut().toString(QKeySequence::NativeText) : QString();
    if (!shortcut.isEmpty()) {
        QFont capFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
        capFont.setPointSizeF(font().pointSizeF() * 10.5 / 12.5);
        const QFontMetrics capMetrics(capFont);
        const int capWidth = capMetrics.horizontalAdvance(shortcut) + 12;
        const int capHeight = capMetrics.height() + 2;
        const QRectF cap(right - capWidth, (height() - capHeight) / 2.0, capWidth, capHeight);
        p.setPen(QPen(muted(c.border), 1));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(cap.adjusted(0.5, 0.5, -0.5, -0.5), 5, 5);
        p.setFont(capFont);
        p.setPen(muted(c.hintText));
        p.drawText(cap, Qt::AlignCenter, shortcut);
        right = int(cap.left()) - 8;
    }

    p.setFont(font());
    p.setPen(muted(c.hintText));
    const QRect textRect(x, 0, qMax(0, right - x), height());
    p.drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft,
               fontMetrics().elidedText(tr("Search commands"), Qt::ElideRight, textRect.width()));
}

} // namespace openswmmvis::ui
