/**
 * @file      controlactionlabel.cpp
 * @brief     The picked control action beside its link on the map (G23).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "map/controlactionlabel.h"

#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"

#include <QPainter>
#include <QPainterPath>

void ControlActionLabel::set(const QString &link, const QString &text, const QPointF &at)
{
    mLink = link;
    mText = text;
    mAt = at;
}

void ControlActionLabel::paintOverlay(QPainter &p, const SceneToPixel &toPixel) const
{
    if (mText.isEmpty())
        return;
    const openswmmvis::ui::ThemeColors &c = openswmmvis::ui::ThemeManager::instance()->colors();
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    QFont font = p.font();
    font.setBold(true);
    QPainterPath path;
    path.addText(toPixel(mAt) + QPointF(14, -8), font, mText);
    // A halo in the surface color keeps it readable over the network and a basemap.
    p.strokePath(path, QPen(c.surfaceRaised, 4.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.fillPath(path, c.accentInk);
    p.restore();
}
