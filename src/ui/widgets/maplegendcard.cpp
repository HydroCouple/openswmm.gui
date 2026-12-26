/**
 * @file      maplegendcard.cpp
 * @brief     A map overlay's legend as a card the user can drag about the map.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/widgets/maplegendcard.h"

#include <QContextMenuEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QtMath>

#include <algorithm>

namespace openswmmvis::ui
{

namespace
{
constexpr int kMargin = 12; // from the map's edges, as the overlays drew their legends
}

MapLegendCard::MapLegendCard(Measure measure, Paint paint, QWidget *map)
    : QWidget(map), mMeasure(std::move(measure)), mPaint(std::move(paint))
{
    setCursor(Qt::OpenHandCursor);
    setToolTip(tr("Drag to move the legend; right-click to put it back"));
    hide();
    if (map)
        map->installEventFilter(this);
}

void MapLegendCard::setPlacement(std::optional<QPointF> placement)
{
    mPlacement = placement;
    place();
}

void MapLegendCard::refresh()
{
    const QSizeF box = mMeasure ? mMeasure(font()) : QSizeF();
    if (box.isEmpty() || !parentWidget()) {
        hide();
        return;
    }
    // One pixel more than the card, for its half-pixel border on each side.
    resize(qCeil(box.width()) + 1, qCeil(box.height()) + 1);
    place();
    show();
    raise();
    update();
}

QRect MapLegendCard::area() const
{
    const QWidget *map = parentWidget();
    const QRect part = mArea ? mArea() : QRect();
    return part.isEmpty() && map ? map->rect() : part;
}

void MapLegendCard::place()
{
    if (!parentWidget())
        return;
    const QRect a = area();
    const QSize room(std::max(0, a.width() - width()), std::max(0, a.height() - height()));
    QPoint at;
    if (mPlacement) {
        at =
            QPoint(qRound(mPlacement->x() * room.width()), qRound(mPlacement->y() * room.height()));
    } else {
        const bool right = mScaleBarAtLeft && mScaleBarAtLeft();
        at = QPoint(right ? a.width() - kMargin - width() : kMargin,
                    a.height() - kMargin - height());
    }
    move(a.left() + std::clamp(at.x(), 0, room.width()),
         a.top() + std::clamp(at.y(), 0, room.height()));
}

void MapLegendCard::paintEvent(QPaintEvent * /*event*/)
{
    if (!mPaint)
        return;
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    mPaint(p, QPointF(0.5, 0.5));
}

void MapLegendCard::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton) {
        QWidget::mousePressEvent(event);
        return;
    }
    mGrab = event->position().toPoint();
    setCursor(Qt::ClosedHandCursor);
    event->accept();
}

void MapLegendCard::mouseMoveEvent(QMouseEvent *event)
{
    const QWidget *map = parentWidget();
    if (!mGrab || !map || !(event->buttons() & Qt::LeftButton)) {
        QWidget::mouseMoveEvent(event);
        return;
    }
    const QPoint at = mapToParent(event->position().toPoint()) - *mGrab;
    const QRect a = area();
    move(std::clamp(at.x(), a.left(), a.left() + std::max(0, a.width() - width())),
         std::clamp(at.y(), a.top(), a.top() + std::max(0, a.height() - height())));
    event->accept();
}

void MapLegendCard::mouseReleaseEvent(QMouseEvent *event)
{
    const QWidget *map = parentWidget();
    if (event->button() != Qt::LeftButton || !mGrab || !map) {
        QWidget::mouseReleaseEvent(event);
        return;
    }
    mGrab.reset();
    setCursor(Qt::OpenHandCursor);
    const QRect a = area();
    const int roomX = a.width() - width(), roomY = a.height() - height();
    mPlacement = QPointF(roomX > 0 ? double(x() - a.left()) / roomX : 0.0,
                         roomY > 0 ? double(y() - a.top()) / roomY : 0.0);
    emit placementChanged();
    event->accept();
}

void MapLegendCard::contextMenuEvent(QContextMenuEvent *event)
{
    QMenu menu(this);
    QAction *reset = menu.addAction(tr("Reset position"));
    reset->setEnabled(mPlacement.has_value());
    if (menu.exec(event->globalPos()) == reset) {
        mPlacement.reset();
        place();
        emit placementChanged();
    }
    event->accept();
}

bool MapLegendCard::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == parentWidget() && event->type() == QEvent::Resize && isVisible())
        place();
    return QWidget::eventFilter(watched, event);
}

} // namespace openswmmvis::ui
