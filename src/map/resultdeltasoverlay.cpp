/**
 * @file      resultdeltasoverlay.cpp
 * @brief     Result deltas on the map (G11): nodes and links colored by how a run changed.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "map/resultdeltasoverlay.h"

#include "render/colorramp.h"
#include "ui/panels/changestyle.h"
#include "ui/theme/thememanager.h"

#include <QCoreApplication>
#include <QLinearGradient>
#include <QPainter>

#include <algorithm>
#include <cmath>

using openswmmvis::history::ResultDeltaModel;

namespace
{

QString tr(const char *text)
{
    return QCoreApplication::translate("ResultDeltasOverlay", text);
}

/// "+1.25", "−0.4", "0".
QString signedNumber(double v)
{
    if (v == 0.0)
        return QStringLiteral("0");
    const QString digits = QString::number(std::abs(v), 'g', 3);
    return (v > 0 ? QStringLiteral("+") : QStringLiteral("\u2212")) + digits;
}

const RasterColorRamp &ramp()
{
    static const RasterColorRamp r = RasterColorRamp::rdBu(0.0, 1.0);
    return r;
}

} // namespace

ResultDeltasOverlay::ResultDeltasOverlay(ResultDeltaModel *model)
{
    setModel(model);
}

void ResultDeltasOverlay::setModel(ResultDeltaModel *model)
{
    mModel = model;
    rebuild();
}

void ResultDeltasOverlay::setModelToScene(std::function<QPointF(const QPointF &)> toScene)
{
    mToScene = std::move(toScene);
}

void ResultDeltasOverlay::rebuild()
{
    mShapes.clear();
    if (!mModel || !mGeometry)
        return;
    const QString kind = ResultDeltaModel::objectKind(mModel->quantity());
    for (const ResultDeltaModel::Delta &d : mModel->deltas()) {
        const QPolygonF where = mGeometry(kind, d.id);
        if (where.isEmpty())
            continue;
        Shape s;
        s.id = d.id;
        s.change = d.change();
        for (const QPointF &p : where)
            s.scene << (mToScene ? mToScene(p) : QPointF(p.x(), -p.y()));
        mShapes.push_back(s);
    }
    // Unchanged objects under the changed ones, the biggest changes on top.
    std::stable_sort(mShapes.begin(), mShapes.end(), [](const Shape &a, const Shape &b) {
        return std::abs(a.change) < std::abs(b.change);
    });
}

QColor ResultDeltasOverlay::colorFor(double change) const
{
    const double max = mModel ? mModel->maxAbsChange() : 0.0;
    if (max <= 0.0 || std::abs(change) <= 1e-6 * max)
        return openswmmvis::ui::ThemeManager::instance()->colors().hintText;
    // The ramp runs red (0) to blue (1): a rise is red.
    return ramp().colorAt(0.5 - 0.5 * std::clamp(change / max, -1.0, 1.0));
}

void ResultDeltasOverlay::paintOverlay(QPainter &p, const SceneToPixel &toPixel) const
{
    if (!mVisible || !mModel)
        return;
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    const QColor casing = openswmmvis::ui::ThemeManager::instance()->colors().text;
    const double max = mModel->maxAbsChange();
    for (const Shape &s : mShapes) {
        QPolygonF px;
        px.reserve(s.scene.size());
        for (const QPointF &q : s.scene)
            px << toPixel(q);
        const QColor color = colorFor(s.change);
        const bool changed = max > 0.0 && std::abs(s.change) > 1e-6 * max;
        if (px.size() == 1) {
            const double r = changed ? 6.0 : 3.5;
            p.setPen(QPen(casing, 1.0));
            p.setBrush(color);
            p.drawEllipse(px.first(), r, r);
            continue;
        }
        p.setBrush(Qt::NoBrush);
        if (changed) {
            p.setPen(QPen(casing, 6.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.drawPolyline(px);
        }
        p.setPen(QPen(color, changed ? 4.5 : 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPolyline(px);
    }
    paintLegend(p);
    p.restore();
}

void ResultDeltasOverlay::paintLegend(QPainter &p) const
{
    if (!mViewSize)
        return;
    const QSizeF view = mViewSize();
    const openswmmvis::ui::ThemeColors &c = openswmmvis::ui::ThemeManager::instance()->colors();
    const QFont font = openswmmvis::ui::scaledFont(p.font(), 12.0 / 13.0);
    const QFont bold = openswmmvis::ui::scaledFont(p.font(), 12.0 / 13.0, QFont::DemiBold);
    const QFontMetricsF fm(font), fmb(bold);
    const double padX = 10.0, padY = 8.0, gap = 4.0, barW = 200.0, barH = 10.0;
    const double row = fm.height();

    const QString title = mModel->title();
    const QString note = !mModel->message().isEmpty() ? mModel->message()
                                                      : tr("%1 · %2 of %3 changed")
                                                            .arg(mModel->subtitle())
                                                            .arg(mModel->changedCount())
                                                            .arg(mModel->deltas().size());
    const bool bar = mModel->message().isEmpty() && mModel->maxAbsChange() > 0.0;
    const double width =
        std::max({fmb.horizontalAdvance(title), fm.horizontalAdvance(note), bar ? barW : 0.0}) +
        2 * padX;
    const double height = 2 * padY + fmb.height() + gap + row + (bar ? gap + barH + 2 + row : 0.0);
    const double left = mScaleBarAtLeft && mScaleBarAtLeft() ? view.width() - 12.0 - width : 12.0;
    const QRectF frame(left, view.height() - 12.0 - height, width, height);
    QColor fill = c.surfaceRaised;
    fill.setAlphaF(0.94f);
    p.setPen(QPen(c.border, 1.0));
    p.setBrush(fill);
    p.drawRoundedRect(frame, 8.0, 8.0);

    double y = frame.top() + padY;
    p.setPen(c.text);
    p.setFont(bold);
    p.drawText(QRectF(frame.left() + padX, y, width, fmb.height()),
               Qt::AlignLeft | Qt::AlignVCenter, title);
    y += fmb.height() + gap;
    p.setFont(font);
    p.setPen(c.hintText);
    p.drawText(QRectF(frame.left() + padX, y, width, row), Qt::AlignLeft | Qt::AlignVCenter, note);
    if (!bar)
        return;
    y += row + gap;
    const QRectF strip(frame.left() + padX, y, barW, barH);
    QLinearGradient g(strip.topLeft(), strip.topRight());
    for (int i = 0; i <= 10; ++i) // left is the biggest fall: blue
        g.setColorAt(i / 10.0, ramp().colorAt(1.0 - i / 10.0));
    p.setPen(QPen(c.border, 1.0));
    p.setBrush(g);
    p.drawRect(strip);
    const double max = mModel->maxAbsChange();
    y += barH + 2;
    p.setPen(c.text);
    p.drawText(QRectF(strip.left(), y, barW / 3, row), Qt::AlignLeft | Qt::AlignVCenter,
               signedNumber(-max));
    p.drawText(QRectF(strip.left() + barW / 3, y, barW / 3, row),
               Qt::AlignHCenter | Qt::AlignVCenter, QStringLiteral("0"));
    p.drawText(QRectF(strip.left() + 2 * barW / 3, y, barW / 3, row),
               Qt::AlignRight | Qt::AlignVCenter, signedNumber(max));
}
