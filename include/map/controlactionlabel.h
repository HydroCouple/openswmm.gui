/**
 * @file      controlactionlabel.h
 * @brief     The picked control action beside its link on the map (screens 21 and 22c, G23):
 *            "PUMP1: 0 → 1".
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef CONTROLACTIONLABEL_H
#define CONTROLACTIONLABEL_H

#include "map/mapoverlay.h"

#include <QObject>
#include <QPointF>
#include <QString>

/// Give it the canvas as parent: the canvas borrows its overlays.
class ControlActionLabel : public QObject, public MapOverlay
{
public:
    using QObject::QObject;

    /// @p at in scene coordinates; an empty @p text draws nothing.
    void set(const QString &link, const QString &text, const QPointF &at);
    QString link() const { return mLink; }
    QString text() const { return mText; }

    void paintOverlay(QPainter &p, const SceneToPixel &toPixel) const override;

private:
    QString mLink;
    QString mText;
    QPointF mAt;
};

#endif // CONTROLACTIONLABEL_H
