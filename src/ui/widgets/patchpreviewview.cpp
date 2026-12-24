/**
 * @file      patchpreviewview.cpp
 * @brief     The Apply patch dialog's dry run preview (screen 04).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/widgets/patchpreviewview.h"

#include "history/patchapplymodel.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"

#include <QFontMetricsF>
#include <QLineF>
#include <QPainter>

#include <algorithm>
#include <cmath>
#include <limits>

namespace openswmmvis::ui
{

namespace
{

using Status = history::PatchApplyModel::Status;

QColor mixed(const QColor &a, const QColor &b, qreal t)
{
    return QColor::fromRgbF(float(a.redF() + (b.redF() - a.redF()) * t),
                            float(a.greenF() + (b.greenF() - a.greenF()) * t),
                            float(a.blueF() + (b.blueF() - a.blueF()) * t));
}

/// Model coordinates (y up) to the widget's pixels.
struct Mapper {
    QRectF extent;
    QRectF frame;
    qreal scale = 1.0;
    QPointF offset;

    Mapper(const QRectF &e, const QRectF &f) : extent(e), frame(f)
    {
        const qreal w = std::max(e.width(), 1e-9), h = std::max(e.height(), 1e-9);
        scale = std::min(f.width() / w, f.height() / h);
        offset = QPointF(f.center().x() - e.center().x() * scale,
                         f.center().y() + e.center().y() * scale);
    }
    QPointF operator()(const QPointF &p) const
    {
        return QPointF(offset.x() + p.x() * scale, offset.y() - p.y() * scale);
    }
    QPolygonF operator()(const QPolygonF &g) const
    {
        QPolygonF out;
        out.reserve(g.size());
        for (const QPointF &p : g)
            out << (*this)(p);
        return out;
    }
};

/// Where a shape's mark goes: a point, halfway along a line, the middle of an outline.
QPointF anchorOf(const QPolygonF &g, bool area)
{
    if (g.size() == 1)
        return g.front();
    if (area)
        return g.boundingRect().center();
    qreal length = 0.0;
    for (int i = 1; i < g.size(); ++i)
        length += QLineF(g[i - 1], g[i]).length();
    qreal walked = 0.0;
    for (int i = 1; i < g.size(); ++i) {
        const QLineF segment(g[i - 1], g[i]);
        if (walked + segment.length() >= length / 2.0 && segment.length() > 0.0)
            return segment.pointAt((length / 2.0 - walked) / segment.length());
        walked += segment.length();
    }
    return g.boundingRect().center();
}

void drawShape(QPainter &p, const QPolygonF &g, bool area)
{
    if (g.size() == 1)
        p.drawEllipse(g.front(), 6.0, 6.0);
    else if (area)
        p.drawPolygon(g);
    else
        p.drawPolyline(g);
}

/// A ring with a small round badge holding "!" or a check.
/// Where the patch has a node: a diamond, 5 px from its center to each corner.
void drawDiamond(QPainter &p, const QPointF &at)
{
    p.drawPolygon(QPolygonF(
        {at + QPointF(0, -5), at + QPointF(5, 0), at + QPointF(0, 5), at + QPointF(-5, 0)}));
}

void drawBadgedRing(QPainter &p, const QPointF &at, const QColor &color, const QColor &onColor,
                    const QColor &fill, bool check)
{
    p.setPen(QPen(color, 2.0));
    p.setBrush(fill);
    p.drawEllipse(at, 10.0, 10.0);
    const QPointF badge = at + QPointF(11.0, -11.0);
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawEllipse(badge, 7.0, 7.0);
    QPen mark(onColor, 1.6);
    mark.setCapStyle(Qt::RoundCap);
    mark.setJoinStyle(Qt::RoundJoin);
    p.setPen(mark);
    if (check) {
        p.drawPolyline(QPolygonF(
            {badge + QPointF(-3.0, 0.0), badge + QPointF(-1.0, 2.5), badge + QPointF(3.2, -2.5)}));
    } else {
        p.drawLine(badge + QPointF(0.0, -3.5), badge + QPointF(0.0, 1.0));
        p.drawPoint(badge + QPointF(0.0, 3.2));
    }
}

} // namespace

PatchPreviewView::PatchPreviewView(QWidget *parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("patchPreview"));
    setAccessibleName(tr("Dry run preview"));
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    connect(ThemeManager::instance(), &ThemeManager::themeChanged, this,
            qOverload<>(&QWidget::update));
}

void PatchPreviewView::setModel(history::PatchApplyModel *model)
{
    if (mModel)
        disconnect(mModel, nullptr, this, nullptr);
    mModel = model;
    if (mModel) {
        connect(mModel, &history::PatchApplyModel::modelReset, this, [this] {
            describe();
            update();
        });
        connect(mModel, &history::PatchApplyModel::answersChanged, this, [this] {
            describe();
            update();
        });
    }
    describe();
    update();
}

void PatchPreviewView::setNetwork(const history::NetworkSketch &network)
{
    mNetwork = network;
    update();
}

void PatchPreviewView::setCaption(const QString &caption)
{
    mCaption = caption;
    describe();
    update();
}

QSize PatchPreviewView::sizeHint() const
{
    return {640, 520};
}

QSize PatchPreviewView::minimumSizeHint() const
{
    return {320, 260};
}

void PatchPreviewView::describe()
{
    if (!mModel) {
        setAccessibleDescription({});
        return;
    }
    // What a screen reader hears in place of the picture.
    QStringList parts;
    const auto add = [&](Status s, const QString &one, const QString &many) {
        const int n = mModel->count(s);
        if (n == 1)
            parts << one;
        else if (n > 1)
            parts << many.arg(n);
    };
    add(Status::Clean, tr("1 object will change"), tr("%1 objects will change"));
    add(Status::Already, tr("1 already applied"), tr("%1 already applied"));
    add(Status::Skipped, tr("1 skipped"), tr("%1 skipped"));
    add(Status::Conflict, tr("1 conflict"), tr("%1 conflicts"));
    add(Status::Resolved, tr("1 conflict resolved"), tr("%1 conflicts resolved"));
    setAccessibleDescription(mCaption.isEmpty() ? parts.join(QStringLiteral(", "))
                                                : mCaption + QStringLiteral(": ") +
                                                      parts.join(QStringLiteral(", ")));
}

void PatchPreviewView::paintEvent(QPaintEvent *)
{
    const ThemeColors &c = ThemeManager::instance()->colors();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(rect(), c.surfaceRaised);

    QFont small = font();
    small.setPointSizeF(small.pointSizeF() * 12.0 / 13.0);
    QFont bold = small;
    bold.setWeight(QFont::DemiBold);
    const QFontMetrics fm(small);

    // The legend along the bottom, as screen 04 draws it; a second row for matching (screen 18).
    const bool matching = mModel && mModel->showsMatches();
    const int legendRow = fm.height() + 8;
    const int legendHeight = legendRow * (matching ? 2 : 1) + 8;
    const QRectF legend(12.5, height() - legendHeight - 12.5, width() - 25.0, legendHeight);
    const QRectF top(12.5, 12.5, width() - 25.0, fm.height() + 10);
    const QRectF frame =
        QRectF(rect()).adjusted(36, top.bottom() + 24, -36, -(legendHeight + 12 + 24));

    // The extent: the network and every shape of the patch.
    qreal x0 = std::numeric_limits<qreal>::max(), y0 = x0, x1 = -x0, y1 = -x0;
    const auto grow = [&](const QPolygonF &g) {
        for (const QPointF &pt : g) {
            x0 = std::min(x0, pt.x());
            y0 = std::min(y0, pt.y());
            x1 = std::max(x1, pt.x());
            y1 = std::max(y1, pt.y());
        }
    };
    for (const QPolygonF &g : mNetwork.areas)
        grow(g);
    for (const QPolygonF &g : mNetwork.lines)
        grow(g);
    grow(QPolygonF(mNetwork.points));
    if (mModel)
        for (const auto &b : mModel->blocks()) {
            grow(b.now);
            grow(b.old);
            if (matching && b.hasAt) {
                grow(QPolygonF({b.at}));
                for (const auto &line : b.lines)
                    grow(QPolygonF({line.to}));
            }
        }

    if (x0 <= x1 && frame.width() > 0 && frame.height() > 0) {
        const Mapper map(QRectF(QPointF(x0, y0), QPointF(x1, y1)), frame);

        // The network as the design draws it (screen 04): subcatchments green, links and nodes
        // blue; lighter shades on a dark surface.
        const bool dark = ThemeManager::instance()->effectiveScheme() == Qt::ColorScheme::Dark;
        const QColor areaLine = dark ? QColor(0x81, 0xC9, 0x95) : QColor(0x2E, 0x7D, 0x32);
        const QColor areaFill =
            dark ? mixed(c.surfaceRaised, areaLine, 0.18) : QColor(0xD9, 0xEE, 0xD6);
        const QColor network = dark ? QColor(0x8A, 0xB4, 0xF8) : QColor(0x27, 0x47, 0xC9);
        p.setPen(QPen(areaLine, 1.0));
        p.setBrush(areaFill);
        for (const QPolygonF &g : mNetwork.areas)
            p.drawPolygon(map(g));
        p.setPen(QPen(network, 1.5));
        p.setBrush(Qt::NoBrush);
        for (const QPolygonF &g : mNetwork.lines)
            p.drawPolyline(map(g));
        p.setPen(Qt::NoPen);
        p.setBrush(network);
        for (const QPointF &pt : mNetwork.points)
            p.drawEllipse(map(pt), 2.5, 2.5);

        // Matching: a line from where the patch has each node to what it matched, then a white
        // diamond on that place (screen 18).
        using MatchLine = history::PatchApplyModel::MatchLine;
        if (matching) {
            for (const auto &b : mModel->blocks())
                for (const MatchLine &line : b.lines) {
                    QPen pen(line.kind == MatchLine::Location ? c.hintText : c.changeConflict, 1.6,
                             line.kind == MatchLine::Far ? Qt::DotLine : Qt::DashLine);
                    pen.setCapStyle(Qt::RoundCap);
                    p.setPen(pen);
                    p.drawLine(map(b.at), map(line.to));
                }
            p.setPen(QPen(c.text, 1.2));
            p.setBrush(c.surfaceRaised);
            for (const auto &b : mModel->blocks())
                if (b.hasAt)
                    drawDiamond(p, map(b.at));
        }

        // The marks; their labels go on top once every mark is drawn.
        struct Label {
            QPointF at;
            QString text;
            QColor color;
        };
        QVector<Label> labels;
        if (mModel) {
            for (int row = 0; row < mModel->blocks().size(); ++row) {
                const auto &b = mModel->blocks()[row];
                const Status s = mModel->status(row);
                const bool removed = b.change == QLatin1String("remove");
                QPolygonF shape = map(removed || b.now.isEmpty() ? b.old : b.now);
                // The target has no such object yet (an ambiguous match): where the patch has it.
                if (shape.isEmpty() && matching && b.hasAt)
                    shape = QPolygonF({map(b.at)});
                if (shape.isEmpty())
                    continue;
                const QPointF at = anchorOf(shape, b.area);
                QColor label = c.text;
                if (s == Status::Conflict || s == Status::Resolved) {
                    const bool resolved = s == Status::Resolved;
                    const QColor ring = resolved ? c.changeAdded : c.changeConflict;
                    drawBadgedRing(p, at, ring, c.accentText,
                                   resolved ? c.changeAddedChip : c.changeConflictChip, resolved);
                    label = resolved ? c.changeAddedChipText : c.changeConflictChipText;
                } else if (s == Status::Already || s == Status::Skipped) {
                    p.setPen(QPen(c.hintText, 2.0));
                    p.setBrush(Qt::NoBrush);
                    p.drawEllipse(at, 9.0, 9.0);
                    label = c.hintText;
                } else if (removed) {
                    QPen pen(c.changeRemoved, 3.0, Qt::DashLine);
                    p.setPen(pen);
                    p.setBrush(Qt::NoBrush);
                    drawShape(p, shape, b.area);
                    label = c.changeRemovedChipText;
                } else if (b.change == QLatin1String("add")) {
                    p.setPen(QPen(c.changeAdded, 3.0, Qt::DashLine));
                    p.setBrush(Qt::NoBrush);
                    drawShape(p, shape, b.area);
                    label = c.changeAddedChipText;
                } else if (b.change == QLatin1String("move") && !b.old.isEmpty()) {
                    // A leader from where it was, dashed, to where it goes.
                    p.setPen(QPen(c.changeAdded, 2.0, Qt::DashLine));
                    p.drawLine(map(b.old.front()), shape.front());
                    p.setPen(QPen(c.changeAdded, 2.0));
                    p.setBrush(Qt::NoBrush);
                    p.drawEllipse(at, 7.0, 7.0);
                    label = c.changeAddedChipText;
                } else {
                    // A changed object: a soft band under it.
                    QColor band = c.changeAdded;
                    band.setAlphaF(0.35f);
                    QPen pen(band, shape.size() == 1 ? 2.0 : 9.0);
                    pen.setCapStyle(Qt::RoundCap);
                    p.setPen(pen);
                    p.setBrush(shape.size() == 1 ? QBrush(band) : QBrush(Qt::NoBrush));
                    if (shape.size() == 1)
                        p.drawEllipse(at, 9.0, 9.0);
                    else
                        drawShape(p, shape, b.area);
                    label = c.changeAddedChipText;
                }
                labels.append({at, b.objectId, label});
            }
        }
        // Each label at the first place around its mark that no mark or label holds.
        const QFontMetricsF bm(bold);
        QVector<QRectF> taken;
        for (const Label &l : labels)
            taken.append(QRectF(l.at - QPointF(12.0, 12.0), QSizeF(24.0, 24.0)));
        p.setFont(bold);
        for (const Label &l : labels) {
            const QSizeF size(bm.horizontalAdvance(l.text), bm.height());
            const QPointF tries[] = {
                {14.0, 2.0},
                {14.0, -2.0 - size.height()},
                {-14.0 - size.width(), 2.0},
                {-14.0 - size.width(), -2.0 - size.height()},
                {-size.width() / 2.0, 14.0},
                {-size.width() / 2.0, -14.0 - size.height()},
            };
            QRectF box(l.at + tries[0], size);
            for (const QPointF &offset : tries) {
                const QRectF candidate(l.at + offset, size);
                const bool free = std::none_of(taken.cbegin(), taken.cend(), [&](const QRectF &r) {
                    return r.intersects(candidate);
                });
                if (free) {
                    box = candidate;
                    break;
                }
            }
            taken.append(box);
            p.setPen(l.color);
            p.drawText(box, Qt::AlignLeft | Qt::AlignVCenter, l.text);
        }
    }

    // The caption, top left.
    if (!mCaption.isEmpty()) {
        p.setFont(bold);
        const QRectF chip(top.left(), top.top(),
                          QFontMetrics(bold).horizontalAdvance(mCaption) + 18.0, top.height());
        p.setPen(QPen(c.border, 1.0));
        p.setBrush(c.surfaceRaised);
        p.drawRoundedRect(chip, 6.0, 6.0);
        p.setPen(c.text);
        p.drawText(chip, Qt::AlignCenter, mCaption);
    }

    // The legend.
    p.setPen(QPen(c.border, 1.0));
    p.setBrush(c.surfaceRaised);
    p.drawRoundedRect(legend, 8.0, 8.0);
    p.setFont(small);
    qreal x = legend.left() + 14.0;
    qreal y = legend.top() + 4.0 + legendRow / 2.0;
    const auto text = [&](const QString &s) {
        p.setPen(c.text);
        p.drawText(QPointF(x, y + fm.ascent() / 2.0 - 1.0), s);
        x += fm.horizontalAdvance(s) + (matching ? 14.0 : 22.0);
    };
    const auto dashed = [&](const QColor &color, const QString &s) {
        p.setPen(QPen(color, 3.0, Qt::DashLine));
        p.drawLine(QPointF(x, y), QPointF(x + 22.0, y));
        x += 30.0;
        text(s);
    };
    dashed(c.changeAdded, tr("Will be added or changed"));
    dashed(c.changeRemoved, tr("Will be removed"));
    p.setPen(QPen(c.hintText, 2.0));
    p.setBrush(Qt::NoBrush);
    p.drawEllipse(QPointF(x + 7.0, y), 6.0, 6.0);
    x += 20.0;
    text(tr("Already applied"));
    p.setPen(QPen(c.changeConflict, 2.0));
    p.setBrush(c.changeConflictChip);
    p.drawEllipse(QPointF(x + 7.0, y), 6.0, 6.0);
    x += 20.0;
    text(tr("Conflict"));
    if (!matching)
        return;
    x = legend.left() + 14.0;
    y += legendRow;
    p.setPen(QPen(c.text, 1.2));
    p.setBrush(c.surfaceRaised);
    drawDiamond(p, QPointF(x + 7.0, y));
    x += 20.0;
    text(tr("Where the patch has it"));
    const auto line = [&](const QColor &color, Qt::PenStyle style, const QString &s) {
        p.setPen(QPen(color, 1.6, style));
        p.drawLine(QPointF(x, y), QPointF(x + 22.0, y));
        x += 30.0;
        text(s);
    };
    line(c.hintText, Qt::DashLine, tr("By location"));
    line(c.changeConflict, Qt::DashLine, tr("More than one candidate"));
    line(c.changeConflict, Qt::DotLine, tr("ID match far away"));
}

} // namespace openswmmvis::ui
