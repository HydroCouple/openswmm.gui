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

void MapLegendCard::place()
{
    const QWidget *map = parentWidget();
    if (!map)
        return;
    const QSize room(std::max(0, map->width() - width()), std::max(0, map->height() - height()));
    QPoint at;
    if (mPlacement) {
        at =
            QPoint(qRound(mPlacement->x() * room.width()), qRound(mPlacement->y() * room.height()));
    } else {
        const bool right = mScaleBarAtLeft && mScaleBarAtLeft();
        at = QPoint(right ? map->width() - kMargin - width() : kMargin,
                    map->height() - kMargin - height());
    }
    move(std::clamp(at.x(), 0, room.width()), std::clamp(at.y(), 0, room.height()));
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
    move(std::clamp(at.x(), 0, std::max(0, map->width() - width())),
         std::clamp(at.y(), 0, std::max(0, map->height() - height())));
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
    const int roomX = map->width() - width(), roomY = map->height() - height();
    mPlacement =
        QPointF(roomX > 0 ? double(x()) / roomX : 0.0, roomY > 0 ? double(y()) / roomY : 0.0);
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
