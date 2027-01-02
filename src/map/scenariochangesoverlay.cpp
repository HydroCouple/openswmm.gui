/**
 * @file      scenariochangesoverlay.cpp
 * @brief     Draws the current compare over the map.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "map/scenariochangesoverlay.h"

#include "history/patchdigest.h"
#include "ui/panels/changestyle.h"
#include "ui/theme/thememanager.h"

#include <QCoreApplication>
#include <QHash>
#include <QPainter>
#include <QPainterPath>

#include <cmath>

using openswmmvis::history::Change;
using openswmmvis::history::ChangeKind;
using openswmmvis::history::PatchObject;
using openswmmvis::history::wktVertices;

namespace
{

constexpr double kBadgeRadius = 9.0; // 18 px circles

// The legend card (design screen 01): four entries in two columns.
constexpr double kLegendSymbol = 18.0, kLegendGap = 6.0, kLegendPadX = 10.0, kLegendPadY = 8.0,
                 kLegendRowGap = 4.0, kLegendColGap = 14.0;

QString tr(const char *text)
{
    return QCoreApplication::translate("ScenarioChangesOverlay", text);
}

QPolygonF toPixels(const QPolygonF &scene, const MapOverlay::SceneToPixel &toPixel)
{
    QPolygonF out;
    out.reserve(scene.size());
    for (const QPointF &p : scene)
        out << toPixel(p);
    return out;
}

/// The point half way along @p line by length; its only point for a point.
QPointF midway(const QPolygonF &line)
{
    if (line.size() < 2)
        return line.value(0);
    double total = 0.0;
    for (qsizetype i = 1; i < line.size(); ++i)
        total += QLineF(line[i - 1], line[i]).length();
    double left = total / 2.0;
    for (qsizetype i = 1; i < line.size(); ++i) {
        const QLineF segment(line[i - 1], line[i]);
        if (segment.length() >= left && segment.length() > 0.0)
            return segment.pointAt(left / segment.length());
        left -= segment.length();
    }
    return line.last();
}

QPointF centroid(const QPolygonF &ring)
{
    QPointF sum;
    for (const QPointF &p : ring)
        sum += p;
    return ring.isEmpty() ? QPointF() : sum / double(ring.size());
}

/// @p line moved @p distance pixels to its left, vertex by vertex.
QPolygonF offsetLine(const QPolygonF &line, double distance)
{
    QPolygonF out;
    for (qsizetype i = 0; i < line.size(); ++i) {
        const QPointF a = line[qMax<qsizetype>(i - 1, 0)];
        const QPointF b = line[qMin<qsizetype>(i + 1, line.size() - 1)];
        QPointF d = b - a;
        const double length = std::hypot(d.x(), d.y());
        if (length <= 0.0) {
            out << line[i];
            continue;
        }
        d /= length;
        out << line[i] + QPointF(-d.y(), d.x()) * distance;
    }
    return out;
}

QPen dashedPen(const QColor &color, double width, double dash, double gap)
{
    QPen pen(color, width);
    pen.setDashPattern({dash / width, gap / width}); // the pattern counts in pen widths
    pen.setCapStyle(Qt::FlatCap);
    return pen;
}

void paintBadge(QPainter &p, const QPointF &at, const QColor &fill, ChangeKind kind)
{
    p.setPen(Qt::NoPen);
    p.setBrush(fill);
    p.drawEllipse(at, kBadgeRadius, kBadgeRadius);
    QPen glyph(Qt::white, 2.0);
    glyph.setCapStyle(Qt::RoundCap);
    p.setPen(glyph);
    p.setBrush(Qt::NoBrush);
    switch (kind) {
    case ChangeKind::Added:
        p.drawLine(at + QPointF(-4.5, 0), at + QPointF(4.5, 0));
        p.drawLine(at + QPointF(0, -4.5), at + QPointF(0, 4.5));
        break;
    case ChangeKind::Removed:
        p.drawLine(at + QPointF(-4.5, 0), at + QPointF(4.5, 0));
        break;
    case ChangeKind::Modified: {
        QPainterPath tilde(at + QPointF(-5, 1));
        tilde.cubicTo(at + QPointF(-3, -3), at + QPointF(-1, 3), at + QPointF(1, -0.5));
        tilde.cubicTo(at + QPointF(2.5, -3), at + QPointF(4, 0), at + QPointF(5, -1));
        p.drawPath(tilde);
        break;
    }
    case ChangeKind::Moved:
        break;
    }
}

void paintLabel(QPainter &p, const QPointF &at, const QString &text, const QColor &ink)
{
    const openswmmvis::ui::ThemeColors &c = openswmmvis::ui::ThemeManager::instance()->colors();
    QFont font = openswmmvis::ui::scaledFont(p.font(), 12.0 / 13.0, QFont::DemiBold);
    QPainterPath path;
    path.addText(at, font, text);
    // A halo of the surface keeps the label legible over any layer.
    p.setPen(QPen(c.surfaceRaised, 3.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    p.drawPath(path);
    p.setPen(Qt::NoPen);
    p.setBrush(ink);
    p.drawPath(path);
}

} // namespace

ScenarioChangesOverlay::ScenarioChangesOverlay(openswmmvis::history::ChangeSetModel *model)
    : mModel(model), mToScene([](const QPointF &p) { return QPointF(p.x(), -p.y()); })
{
    rebuild();
}

void ScenarioChangesOverlay::setModel(openswmmvis::history::ChangeSetModel *model)
{
    mModel = model;
    rebuild();
}

void ScenarioChangesOverlay::setModelToScene(std::function<QPointF(const QPointF &)> toScene)
{
    mToScene = std::move(toScene);
    rebuild();
}

void ScenarioChangesOverlay::setSide(Side side)
{
    mSide = side;
    rebuild();
}

void ScenarioChangesOverlay::rebuild()
{
    mShapes.clear();
    if (!mModel)
        return;
    // One shape per object: added, removed or moved wins over modified, as in the table.
    QHash<QString, qsizetype> at;
    QVector<Change> firsts;
    for (const Change &c : mModel->visibleChanges()) {
        const QString key = c.objectKind + QLatin1Char('\n') + c.objectId;
        const ChangeKind kind = openswmmvis::history::changeKindOf(c);
        const auto found = at.constFind(key);
        if (found != at.constEnd()) {
            Shape &s = mShapes[*found];
            if (s.kind == ChangeKind::Modified && kind != ChangeKind::Modified) {
                s.kind = kind;
                firsts[*found] = c;
            }
            continue;
        }
        at.insert(key, mShapes.size());
        Shape s;
        s.kind = kind;
        s.objectKind = c.objectKind;
        s.objectId = c.objectId;
        mShapes.push_back(s);
        firsts.push_back(c);
    }

    const auto &describe = mModel->describer();
    const auto scene = [this](const QPolygonF &model) {
        QPolygonF out;
        out.reserve(model.size());
        for (const QPointF &p : model)
            out << mToScene(p);
        return out;
    };
    QVector<Shape> drawn;
    for (qsizetype i = 0; i < mShapes.size(); ++i) {
        Shape s = mShapes[i];
        const PatchObject *o = mModel->patchObject(s.objectKind, s.objectId);
        const QPolygonF live =
            describe.geometry ? describe.geometry(s.objectKind, s.objectId) : QPolygonF();
        QPolygonF now, old;
        switch (s.kind) {
        case ChangeKind::Removed:
            old = o ? wktVertices(o->geometry) : QPolygonF();
            break;
        case ChangeKind::Added:
            now = !live.isEmpty() || !o ? live : wktVertices(o->geometry);
            break;
        case ChangeKind::Modified:
            now = live;
            break;
        case ChangeKind::Moved:
            now = o && !o->newGeometry.isEmpty() ? wktVertices(o->newGeometry) : live;
            old = o ? wktVertices(o->oldGeometry) : QPolygonF();
            if (old.isEmpty()) {
                if (const std::optional<QPointF> was = mModel->oldPosition(firsts[i]))
                    old = QPolygonF({*was});
            }
            break;
        }
        // Beside each other, each map draws what its own model holds.
        if ((mSide == Side::Target && s.kind == ChangeKind::Removed) ||
            (mSide == Side::Base && s.kind == ChangeKind::Added))
            continue;
        if (mSide == Side::Base && s.kind == ChangeKind::Moved)
            now.clear();
        if (now.isEmpty() && old.isEmpty())
            continue; // options, sections, curves: no place on the map
        s.area = s.objectKind == QLatin1String("subcatchment");
        s.label = s.objectId;
        if (s.kind == ChangeKind::Moved && mSide == Side::Base) {
            s.label = tr("%1 before the move").arg(s.objectId);
        } else if (s.kind == ChangeKind::Moved && now.size() == 1 && old.size() == 1) {
            const double d = std::hypot(now[0].x() - old[0].x(), now[0].y() - old[0].y());
            const QString amount = QString::number(d, 'f', d < 10.0 ? 1 : 0);
            const QString units = mModel->mapUnits();
            s.label = units.isEmpty() ? tr("%1 moved %2").arg(s.objectId, amount)
                                      : tr("%1 moved %2 %3").arg(s.objectId, amount, units);
        }
        s.now = scene(now);
        s.old = scene(old);
        drawn.push_back(s);
    }
    mShapes = drawn;
}

void ScenarioChangesOverlay::paintOverlay(QPainter &p, const SceneToPixel &toPixel) const
{
    if (!mVisible || !mModel)
        return;
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    // Halos under everything, then ghosts, then the new geometry.
    for (ChangeKind kind :
         {ChangeKind::Modified, ChangeKind::Removed, ChangeKind::Moved, ChangeKind::Added})
        for (const Shape &s : mShapes)
            if (s.kind == kind)
                paintShape(p, s, toPixel);
    for (const Shape &s : mShapes)
        if (s.objectKind == mModel->selectedKind() && s.objectId == mModel->selectedId())
            paintSelection(p, s, toPixel);
    p.restore();
}

void ScenarioChangesOverlay::paintShape(QPainter &p, const Shape &s,
                                        const SceneToPixel &toPixel) const
{
    const openswmmvis::ui::ThemeColors &c = openswmmvis::ui::ThemeManager::instance()->colors();
    const openswmmvis::ui::ChangeKindColors k = openswmmvis::ui::changeKindColors(s.kind);
    const QPolygonF now = toPixels(s.now, toPixel);
    const QPolygonF old = toPixels(s.old, toPixel);
    const auto draw = [&p, &s](const QPolygonF &shape) {
        if (shape.size() == 1)
            p.drawEllipse(shape.first(), 6.0, 6.0);
        else if (s.area)
            p.drawPolygon(shape);
        else
            p.drawPolyline(shape);
    };
    QPointF badge;
    p.setBrush(Qt::NoBrush);
    switch (s.kind) {
    case ChangeKind::Added: {
        QPen pen(k.stroke, 4.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        p.setPen(pen);
        draw(now);
        badge = s.area ? centroid(now) : midway(now);
        break;
    }
    case ChangeKind::Removed:
        p.setPen(dashedPen(k.stroke, 3.0, 7.0, 5.0));
        draw(old);
        badge = s.area ? centroid(old) : midway(old);
        break;
    case ChangeKind::Modified: {
        QColor halo = c.changeModifiedHalo;
        halo.setAlphaF(0.5f);
        if (now.size() == 1) {
            QColor fill = c.changeModifiedHalo;
            fill.setAlphaF(0.35f);
            p.setPen(QPen(k.stroke, 1.5));
            p.setBrush(fill);
            p.drawEllipse(now.first(), 12.0, 12.0);
            p.setBrush(Qt::NoBrush);
        } else {
            p.setPen(QPen(halo, 12.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            draw(now);
        }
        badge = s.area ? centroid(now) : midway(now);
        break;
    }
    case ChangeKind::Moved:
        // The base map shows the old spot itself, ghost or not.
        if ((mGhost || mSide == Side::Base) && !old.isEmpty()) {
            p.setPen(dashedPen(k.stroke, 1.5, 3.0, 2.0));
            if (old.size() == 1) {
                p.drawEllipse(old.first(), 7.0, 7.0);
                if (now.size() == 1) {
                    // The leader runs from the old ring's edge to the new spot.
                    QLineF leader(old.first(), now.first());
                    if (leader.length() > 14.0) {
                        leader.setP1(leader.pointAt(7.0 / leader.length()));
                        leader.setP2(leader.pointAt(1.0 - 7.0 / leader.length()));
                        p.drawLine(leader);
                    }
                }
            } else {
                draw(old);
            }
        }
        if (now.size() == 1) {
            p.setPen(QPen(k.stroke, 3.0));
            p.drawEllipse(now.first(), 6.0, 6.0);
        }
        break;
    }
    if (s.kind != ChangeKind::Moved && !badge.isNull()) {
        const QPointF at =
            (s.now.size() == 1 || s.old.size() == 1) ? badge + QPointF(13, -13) : badge;
        paintBadge(p, at, k.stroke, s.kind);
        paintLabel(p, at + QPointF(kBadgeRadius + 4, kBadgeRadius + 8), s.label, k.chipText);
    } else if (s.kind == ChangeKind::Moved) {
        const QPolygonF where = now.isEmpty() ? old : now;
        const QPointF at = where.size() == 1 ? where.first() : midway(where);
        paintLabel(p, at + QPointF(12, -8), s.label, k.chipText);
    }
}

void ScenarioChangesOverlay::paintSelection(QPainter &p, const Shape &s,
                                            const SceneToPixel &toPixel) const
{
    const openswmmvis::ui::ThemeColors &c = openswmmvis::ui::ThemeManager::instance()->colors();
    const QPolygonF shape = toPixels(s.now.isEmpty() ? s.old : s.now, toPixel);
    p.setPen(dashedPen(c.accent, 2.0, 4.0, 3.0));
    p.setBrush(Qt::NoBrush);
    if (shape.size() == 1) {
        p.drawEllipse(shape.first(), 16.0, 16.0);
    } else if (s.area) {
        p.drawPolygon(shape);
    } else {
        p.drawPolyline(offsetLine(shape, 9.0));
        p.drawPolyline(offsetLine(shape, -9.0));
    }
}

namespace
{

/// The legend's entries and measures for a base font.
struct LegendLayout {
    QFont font;
    QString names[4];
    double row = 0.0;
    double colWidth[2] = {0.0, 0.0};
    QSizeF box;
};

LegendLayout legendLayout(const QFont &base)
{
    LegendLayout l{openswmmvis::ui::scaledFont(base, 12.0 / 13.0),
                   {tr("Added"), tr("Modified"), tr("Removed"), tr("Moved (old spot)")}};
    const QFontMetricsF fm(l.font);
    l.row = qMax(fm.height(), 10.0);
    for (int i = 0; i < 4; ++i)
        l.colWidth[i / 2] =
            qMax(l.colWidth[i / 2], kLegendSymbol + kLegendGap + fm.horizontalAdvance(l.names[i]));
    l.box = QSizeF(2 * kLegendPadX + l.colWidth[0] + kLegendColGap + l.colWidth[1],
                   2 * kLegendPadY + 2 * l.row + kLegendRowGap);
    return l;
}

} // namespace

QSizeF ScenarioChangesOverlay::legendSize(const QFont &base) const
{
    return mVisible && mModel ? legendLayout(base).box : QSizeF();
}

void ScenarioChangesOverlay::paintLegend(QPainter &p, const QPointF &topLeft) const
{
    const openswmmvis::ui::ThemeColors &c = openswmmvis::ui::ThemeManager::instance()->colors();
    const LegendLayout l = legendLayout(p.font());
    const QFont &font = l.font;
    const auto &names = l.names;
    const auto &colWidth = l.colWidth;
    const double symbol = kLegendSymbol, gap = kLegendGap, padX = kLegendPadX, padY = kLegendPadY,
                 rowGap = kLegendRowGap, colGap = kLegendColGap, row = l.row;
    const QRectF frame(topLeft, l.box);
    QColor fill = c.surfaceRaised;
    fill.setAlphaF(0.94f);
    p.setPen(QPen(c.border, 1.0));
    p.setBrush(fill);
    p.drawRoundedRect(frame, 8.0, 8.0);
    p.setFont(font);
    for (int i = 0; i < 4; ++i) {
        // Column-major, as the design: Added and Modified on the left.
        const double x = frame.left() + padX + (i / 2) * (colWidth[0] + colGap);
        const double y = frame.top() + padY + (i % 2) * (row + rowGap);
        const QPointF mid(x + symbol / 2, y + row / 2);
        p.setBrush(Qt::NoBrush);
        switch (i) {
        case 0:
            p.setPen(Qt::NoPen);
            p.setBrush(c.changeAdded);
            p.drawRect(QRectF(x, mid.y() - 2, symbol, 4));
            break;
        case 1: {
            QColor halo = c.changeModifiedHalo;
            halo.setAlphaF(0.6f);
            p.setPen(Qt::NoPen);
            p.setBrush(halo);
            p.drawRoundedRect(QRectF(x, mid.y() - 4, symbol, 8), 4, 4);
            break;
        }
        case 2:
            p.setPen(dashedPen(c.changeRemoved, 3.0, 7.0, 5.0));
            p.drawLine(QPointF(x, mid.y()), QPointF(x + symbol, mid.y()));
            break;
        case 3:
            p.setPen(dashedPen(c.changeMoved, 1.5, 3.0, 2.0));
            p.drawEllipse(mid, 5.0, 5.0);
            break;
        }
        p.setPen(c.text);
        p.drawText(QRectF(x + symbol + gap, y, colWidth[i / 2], row),
                   Qt::AlignLeft | Qt::AlignVCenter, names[i]);
    }
}
