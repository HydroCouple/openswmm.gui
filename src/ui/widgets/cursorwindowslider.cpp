/**
 * @file      cursorwindowslider.cpp
 * @brief     Replaces the two-thumb RangeSliderWidget on the animation toolbar.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/widgets/cursorwindowslider.h"

#include "ui/accessibility/customaccessible.h"

#include <QCoreApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPaintEvent>
#include <QPalette>

#include <algorithm>

namespace openswmmvis::ui
{

namespace
{
constexpr int kThumbHalfW = 5; // thumb width = 10 px
constexpr int kTrackHeight = 6;
constexpr int kMargin = kThumbHalfW + 2; // gutter so the thumb doesn't clip
} // namespace

CursorWindowSlider::CursorWindowSlider(QWidget *parent) : QWidget(parent)
{
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setMinimumHeight(24);
}

void CursorWindowSlider::setCursorNorm(qreal v)
{
    v = std::clamp(v, qreal(0.0), qreal(1.0));
    if (qFuzzyCompare(m_cursor, v))
        return;
    m_cursor = v;
    update();
    emit cursorChanged(m_cursor);
}

void CursorWindowSlider::setWindowNorm(qreal w)
{
    w = std::clamp(w, qreal(0.0), qreal(1.0));
    if (qFuzzyCompare(m_windowNorm, w))
        return;
    m_windowNorm = w;
    update();
    emit windowNormChanged(m_windowNorm);
}

void CursorWindowSlider::setCursorByUser(qreal v)
{
    const qreal before = m_cursor;
    setCursorNorm(v);
    // 2026-07-19 — a keyboard nudge is a complete gesture: mark it ended so
    // the host's coalescing seek fires immediately instead of after the
    // trailing-edge timer.
    emit cursorReleased(m_cursor);
    if (m_cursor != before)
        accessibility::announceValue(this);
}

void CursorWindowSlider::setValueFormatter(std::function<QString(qreal)> formatter)
{
    m_formatter = std::move(formatter);
}

void CursorWindowSlider::setMarks(const QVector<qreal> &marks)
{
    if (m_marks == marks)
        return;
    m_marks = marks;
    update();
}

QString CursorWindowSlider::valueText() const
{
    return m_formatter ? m_formatter(m_cursor) : tr("%1%").arg(qRound(m_cursor * 100.0));
}

int CursorWindowSlider::trackLeft() const noexcept
{
    return kMargin;
}
int CursorWindowSlider::trackRight() const noexcept
{
    return width() - kMargin;
}
int CursorWindowSlider::trackWidth() const noexcept
{
    return std::max(1, trackRight() - trackLeft());
}

qreal CursorWindowSlider::pixelToNorm(int px) const noexcept
{
    const qreal n = qreal(px - trackLeft()) / qreal(trackWidth());
    return std::clamp(n, qreal(0.0), qreal(1.0));
}

int CursorWindowSlider::normToPixel(qreal v) const noexcept
{
    v = std::clamp(v, qreal(0.0), qreal(1.0));
    return trackLeft() + int(v * trackWidth() + 0.5);
}

bool CursorWindowSlider::overThumb(const QPoint &p) const noexcept
{
    return std::abs(p.x() - normToPixel(m_cursor)) <= kThumbHalfW + 2;
}

void CursorWindowSlider::paintEvent(QPaintEvent * /*e*/)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QPalette pal = palette();
    const int trackY = (height() - kTrackHeight) / 2;
    const QRect trackRect(trackLeft(), trackY, trackWidth(), kTrackHeight);

    // Inactive track.
    p.setPen(Qt::NoPen);
    p.setBrush(pal.color(QPalette::Mid));
    p.drawRoundedRect(trackRect, 3, 3);

    // Look-back window band: [cursor − windowNorm, cursor], clamped at 0. This
    // is the "range rendered around the slider" — a non-interactive decoration
    // whose width is driven entirely by the Window spin box, not by a thumb.
    const qreal loN = std::max(qreal(0.0), m_cursor - m_windowNorm);
    const int xLo = normToPixel(loN);
    const int xCur = normToPixel(m_cursor);
    const QRect bandRect(xLo, trackY, std::max(0, xCur - xLo), kTrackHeight);
    p.setBrush(pal.color(QPalette::Accent));
    p.drawRoundedRect(bandRect, 3, 3);

    // Marks across the track, one line per pixel however many fall on it.
    p.setPen(QPen(pal.color(QPalette::Text), 1));
    int last = -1;
    for (const qreal mark : m_marks) {
        const int x = normToPixel(mark);
        if (x != last)
            p.drawLine(QPointF(x + 0.5, trackY - 3), QPointF(x + 0.5, trackY + kTrackHeight + 3));
        last = x;
    }

    // Single cursor thumb — a short fixed-height pill centered on the
    // track, not a height-proportional slab (a tall host row would
    // otherwise stretch it).
    const int thumbH = std::min(height() - 2, 18);
    QRect t(xCur - kThumbHalfW, (height() - thumbH) / 2, 2 * kThumbHalfW, thumbH);
    p.setBrush(pal.color(QPalette::Button));
    p.setPen(QPen(pal.color(QPalette::Dark), 1));
    p.drawRoundedRect(t, 3, 3);

    // Focus: outline the thumb in the text color so it reads on any theme.
    if (hasFocus()) {
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(pal.color(QPalette::Text), 2));
        p.drawRoundedRect(QRectF(t).adjusted(-1.5, -0.5, 1.5, 0.5), 3, 3);
    }
}

void CursorWindowSlider::mousePressEvent(QMouseEvent *e)
{
    if (e->button() != Qt::LeftButton) {
        QWidget::mousePressEvent(e);
        return;
    }
    m_dragging = true;
    setCursor(Qt::SizeHorCursor);
    setCursorNorm(pixelToNorm(e->pos().x())); // click-to-seek, then drag
    setFocus();
    e->accept();
}

void CursorWindowSlider::mouseMoveEvent(QMouseEvent *e)
{
    if (!m_dragging) {
        // Hover hint over the thumb.
        setCursor(overThumb(e->pos()) ? Qt::SizeHorCursor : Qt::ArrowCursor);
        QWidget::mouseMoveEvent(e);
        return;
    }
    setCursorNorm(pixelToNorm(e->pos().x()));
    e->accept();
}

void CursorWindowSlider::mouseReleaseEvent(QMouseEvent *e)
{
    if (m_dragging) {
        m_dragging = false;
        setCursor(Qt::ArrowCursor);
        // 2026-07-19 — end-of-gesture marker so the host can coalesce the
        // per-pixel cursorChanged stream but still seek exactly to where
        // the thumb was dropped.
        emit cursorReleased(m_cursor);
        accessibility::announceValue(this);
        e->accept();
        return;
    }
    QWidget::mouseReleaseEvent(e);
}

void CursorWindowSlider::keyPressEvent(QKeyEvent *e)
{
    // Arrow keys nudge the cursor by 1% (5% with Shift); Home/End jump to the
    // timeline ends. The window band follows the cursor (its width is unchanged).
    const qreal step = (e->modifiers() & Qt::ShiftModifier) ? 0.05 : 0.01;
    switch (e->key()) {
    case Qt::Key_Left:
        setCursorByUser(m_cursor - step);
        break;
    case Qt::Key_Right:
        setCursorByUser(m_cursor + step);
        break;
    case Qt::Key_Home:
        setCursorByUser(0.0);
        break;
    case Qt::Key_End:
        setCursorByUser(1.0);
        break;
    default:
        QWidget::keyPressEvent(e);
        return;
    }
    e->accept();
}

namespace
{

/** Screen-reader view of the animation slider: the cursor as the host's text. */
class CursorWindowSliderAccessible : public accessibility::SliderAccessible
{
public:
    explicit CursorWindowSliderAccessible(CursorWindowSlider *slider) : SliderAccessible(slider) {}

    QVariant currentValue() const override { return slider()->cursorNorm(); }
    void setCurrentValue(const QVariant &value) override
    {
        slider()->setCursorByUser(value.toDouble());
    }

protected:
    QString valueText() const override { return slider()->valueText(); }
    QString descriptionText() const override
    {
        return CursorWindowSlider::tr("Left and Right move the time (hold Shift for larger "
                                      "steps); Home and End go to the start and the end.");
    }

private:
    CursorWindowSlider *slider() const { return static_cast<CursorWindowSlider *>(widget()); }
};

void registerCursorWindowSliderAccessible()
{
    QAccessible::installFactory(
        &accessibility::createAccessible<CursorWindowSlider, CursorWindowSliderAccessible>);
}

} // namespace

Q_COREAPP_STARTUP_FUNCTION(registerCursorWindowSliderAccessible)

} // namespace openswmmvis::ui
