/**
 * @file      changestyle.h
 * @brief     The change kinds' colors and chips, shared by the Changes table, the Change details
 *            panel, the compare bar and the map overlay.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Colors come from the theme's change* tokens (brief, section 3), so light and dark both hold.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef CHANGESTYLE_H
#define CHANGESTYLE_H

#include "history/changesetmodel.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"

#include <QFont>
#include <QFontMetrics>
#include <QPainter>

namespace openswmmvis::ui
{

struct ChangeKindColors {
    QColor stroke;   ///< map strokes, chip dots and outlines
    QColor chip;     ///< chip fill
    QColor chipText; ///< chip label
};

inline ChangeKindColors changeKindColors(history::ChangeKind kind)
{
    const ThemeColors &c = ThemeManager::instance()->colors();
    switch (kind) {
    case history::ChangeKind::Added:
        return {c.changeAdded, c.changeAddedChip, c.changeAddedChipText};
    case history::ChangeKind::Removed:
        return {c.changeRemoved, c.changeRemovedChip, c.changeRemovedChipText};
    case history::ChangeKind::Modified:
        return {c.changeModified, c.changeModifiedChip, c.changeModifiedChipText};
    case history::ChangeKind::Moved:
        return {c.changeMoved, c.changeMovedChip, c.changeMovedChipText};
    }
    return {c.changeInfo, c.changeInfoChip, c.changeInfoChipText};
}

/// @p f at @p factor of its size (the mockup's sizes relative to its 13 px base).
inline QFont scaledFont(QFont f, qreal factor, QFont::Weight weight = QFont::Normal)
{
    if (f.pointSizeF() > 0)
        f.setPointSizeF(f.pointSizeF() * factor);
    else if (f.pixelSize() > 0)
        f.setPixelSize(qMax(1, qRound(f.pixelSize() * factor)));
    f.setWeight(weight);
    return f;
}

/// The chip font: 11.5 px semibold at a 13 px base.
inline QFont chipFont(const QFont &base)
{
    return scaledFont(base, 11.5 / 13.0, QFont::DemiBold);
}

/// The width a chip of @p kind takes in @p font.
inline int chipWidth(history::ChangeKind kind, const QFont &font)
{
    return QFontMetrics(font).horizontalAdvance(history::changeKindName(kind)) + 16;
}

/// A fully rounded chip naming @p kind, vertically centred in @p row from its left edge.
inline QRect paintChangeChip(QPainter *p, const QRect &row, history::ChangeKind kind,
                             const QFont &font)
{
    const ChangeKindColors colors = changeKindColors(kind);
    const int height = QFontMetrics(font).height() + 4;
    const QRect chip(row.left(), row.center().y() - height / 2 + 1, chipWidth(kind, font), height);
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    p->setPen(Qt::NoPen);
    p->setBrush(colors.chip);
    p->drawRoundedRect(chip, height / 2.0, height / 2.0);
    p->setPen(colors.chipText);
    p->setFont(font);
    p->drawText(chip, Qt::AlignCenter, history::changeKindName(kind));
    p->restore();
    return chip;
}

} // namespace openswmmvis::ui

#endif // CHANGESTYLE_H
