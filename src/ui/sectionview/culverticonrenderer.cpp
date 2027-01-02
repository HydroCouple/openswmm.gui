/**
 * @file      culverticonrenderer.cpp
 * @brief     Schematic drawings of the FHWA HDS-5 culvert inlets (see the header).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/sectionview/culverticonrenderer.h"

#include "ui/properties/culvertcodes.h"
#include "ui/sectionview/sectiondiagram.h"

#include <QCoreApplication>
#include <QPainter>
#include <QPainterPathStroker>
#include <QPixmap>
#include <QPixmapCache>
#include <QTransform>
#include <QtMath>

#include <algorithm>
#include <cmath>

namespace openswmmvis::sectionview
{

namespace
{

QString tr(const char *s)
{
    return QCoreApplication::translate("openswmmvis::sectionview", s);
}

// --- Geometry, in barrel units (see the header) -----------------------------------------------

constexpr double kWallThickness = 0.28; ///< headwall thickness, section and plan
constexpr double kHeadwallTop = 1.45;   ///< headwall top above the invert (section, front)
constexpr double kFooting = -0.25;      ///< headwall footing below the invert
constexpr double kSlopeRun = 1.0;       ///< fill slope run per unit rise (schematic 1:1)
constexpr double kSlopeTop = 2.2;       ///< fill slopes are drawn up to here (clipped)
constexpr double kWingLength = 0.8;     ///< wingwall length in plan
constexpr double kWingOffset = 0.15;    ///< set-back of offset wingwalls from the barrel edge
constexpr double kThroatX = 1.2;        ///< tapered inlets: face (x = 0) to throat
constexpr double kBendX = 0.7;          ///< slope-tapered inlets: face to bend (2:1 fall)
constexpr double kFall = 0.35;          ///< slope-tapered inlets: throat below the streambed

// The part of each view a drawing shows; widened or heightened to the target's shape.
const QRectF kSectionWindow(-0.9, -0.62, 3.2, 2.67); // x, y (bottom), width, height; y up
const QRectF kPlanWindow(-1.0, -1.45, 2.9, 2.9);
const QRectF kFrontWindow(-1.3, -0.38, 2.6, 2.0);

bool hasHeadwall(const CulvertInletInfo &i)
{
    switch (i.end) {
    case CulvertEnd::Projecting:
    case CulvertEnd::Mitered:
        return false;
    case CulvertEnd::TaperedThroat:
        return i.edge != CulvertEdge::ThinWall; // "tapered inlet, thin edge projecting"
    default:
        return true;
    }
}

bool isTapered(const CulvertInletInfo &i)
{
    return i.end == CulvertEnd::TaperedThroat || i.end == CulvertEnd::SideTapered ||
           i.end == CulvertEnd::SlopeTapered;
}

/*! HDS-5 charts 55 and 57 are throat control; the other tapered-inlet charts face control. */
bool throatControl(const CulvertInletInfo &i)
{
    return qstrcmp(i.chart, "55") == 0 || qstrcmp(i.chart, "57") == 0;
}

/*! Half the width of a tapered inlet's face in plan. */
double faceHalfWidth(const CulvertInletInfo &i)
{
    return i.barrel == CulvertBarrel::Circular ? 0.8 : 0.85;
}

double bevelAngle(const CulvertInletInfo &i)
{
    return i.edgeAngleDeg > 0 ? i.edgeAngleDeg : 45.0;
}

/*! Barrel wall thickness in the section and the front view. */
double barrelWall(const CulvertInletInfo *i)
{
    if (!i)
        return 0.08;
    if (i->edge == CulvertEdge::ThinWall)
        return 0.05;
    return i->material == CulvertMaterial::CorrugatedMetal ? 0.06 : 0.12;
}

/*! The edge treatment at @p c, the crown's upstream end: what is cut from the wall (groove,
 *  bevel, chamfer) or added to it (a thick wall's collar). */
QPolygonF edgeDetailAt(const CulvertInletInfo &i, QPointF c)
{
    switch (i.edge) {
    case CulvertEdge::Groove:
        return {c, c + QPointF(0.16, 0), c + QPointF(0.16, 0.05), c + QPointF(0, 0.05)};
    case CulvertEdge::Bevel: {
        const double d = 0.2;
        return {c, c + QPointF(d, 0),
                c + QPointF(0, d * std::tan(qDegreesToRadians(bevelAngle(i))))};
    }
    case CulvertEdge::Chamfer:
        return {c, c + QPointF(0.07, 0), c + QPointF(0, 0.07)};
    case CulvertEdge::ThickWall:
        return {c, c + QPointF(0.3, 0), c + QPointF(0.3, 0.2), c + QPointF(0, 0.2)};
    case CulvertEdge::Square:
    case CulvertEdge::ThinWall:
        break;
    }
    return {};
}

/*! Points along an ellipse arc, counterclockwise from @p t0 to @p t1 (radians). */
QPolygonF ellipseArc(QPointF center, double a, double b, double t0, double t1, int n = 48)
{
    QPolygonF out;
    for (int k = 0; k <= n; ++k) {
        const double t = t0 + (t1 - t0) * k / n;
        out << center + QPointF(a * std::cos(t), b * std::sin(t));
    }
    return out;
}

/*! The barrel of @p barrel seen from the front, invert at y = 0, 1 high, centered on x = 0. */
QPolygonF frontBarrel(CulvertBarrel barrel)
{
    switch (barrel) {
    case CulvertBarrel::Circular:
        return ellipseArc({0, 0.5}, 0.5, 0.5, 0, 2 * M_PI);
    case CulvertBarrel::Box:
        return QPolygonF(QRectF(-0.65, 0, 1.3, 1));
    case CulvertBarrel::HorizontalEllipse:
        return ellipseArc({0, 0.5}, 0.775, 0.5, 0, 2 * M_PI);
    case CulvertBarrel::VerticalEllipse:
        return ellipseArc({0, 0.5}, 0.325, 0.5, 0, 2 * M_PI);
    case CulvertBarrel::PipeArch: {
        QPolygonF out = ellipseArc({0, 0.38}, 0.8, 0.62, 0, M_PI, 32);
        out << ellipseArc({0, 0.38}, 0.8, 0.38, M_PI, 2 * M_PI, 32);
        return out;
    }
    case CulvertBarrel::Arch: // on footings, the streambed its floor
        return ellipseArc({0, 0}, 0.8, 1.0, 0, M_PI);
    }
    return {};
}

/*! @p outline scaled to 1 high with its invert at y = 0, centered on x = 0. */
QPolygonF normalizedOutline(const QPolygonF &outline)
{
    const QRectF b = outline.boundingRect();
    if (b.height() <= 0)
        return {};
    QPolygonF out;
    for (const QPointF &q : outline)
        out << QPointF((q.x() - b.center().x()) / b.height(), (q.y() - b.top()) / b.height());
    return out;
}

/*! @p poly grown by @p by on every side (about its center; about its bottom when @p onFloor). */
QPolygonF grown(const QPolygonF &poly, double by, bool onFloor = false)
{
    const QRectF b = poly.boundingRect();
    if (b.width() <= 0 || b.height() <= 0)
        return poly;
    const double sx = (b.width() + 2 * by) / b.width();
    const double sy = (b.height() + (onFloor ? by : 2 * by)) / b.height();
    const QPointF c = onFloor ? QPointF(b.center().x(), b.top()) : b.center();
    QPolygonF out;
    for (const QPointF &q : poly)
        out << c + QPointF((q.x() - c.x()) * sx, (q.y() - c.y()) * sy);
    return out;
}

/*! @p line with a wave of amplitude @p amp and wavelength @p wave across it; a zigzag when
 *  @p zigzag (a rough throat), a sine otherwise (corrugations). */
QPolygonF waved(const QLineF &line, double amp, double wave, bool zigzag = false)
{
    const double len = line.length();
    if (len <= 0)
        return {line.p1(), line.p2()};
    const QPointF along = (line.p2() - line.p1()) / len;
    const QPointF across(-along.y(), along.x());
    const int n = zigzag ? int(len / (wave / 2)) : int(len / wave * 12);
    QPolygonF out;
    for (int k = 0; k <= n; ++k) {
        const double s = len * k / std::max(n, 1);
        const double off = zigzag ? ((k % 2) ? amp : -amp) : amp * std::sin(2 * M_PI * s / wave);
        out << line.p1() + along * s + across * off;
    }
    return out;
}

QColor blend(const QColor &a, const QColor &b, double t)
{
    return QColor::fromRgbF(float(a.redF() + (b.redF() - a.redF()) * t),
                            float(a.greenF() + (b.greenF() - a.greenF()) * t),
                            float(a.blueF() + (b.blueF() - a.blueF()) * t));
}

// --- Painting -----------------------------------------------------------------------------------

/*! Colors of one drawing; "no culvert" draws everything muted. */
struct Ink {
    QColor soil, structure, conduit, band, line, accent, text, muted;
    double px = 1.2; ///< stroke width in pixels

    Ink(const QPalette &pal, bool none, double strokePx)
        : soil(diagramFillColor(DiagramRole::Soil, pal)),
          structure(diagramFillColor(DiagramRole::Structure, pal)),
          conduit(diagramFillColor(none ? DiagramRole::Muted : DiagramRole::Conduit, pal)),
          band(diagramFillColor(DiagramRole::Accent, pal)),
          line(none ? pal.color(QPalette::Mid) : diagramStrokeColor(DiagramRole::Conduit, pal)),
          accent(diagramStrokeColor(DiagramRole::Accent, pal)),
          text(pal.color(QPalette::WindowText)),
          muted(blend(pal.color(QPalette::WindowText), pal.color(QPalette::Base), 0.4)),
          px(strokePx)
    {
    }

    QPen pen(const QColor &c, double scale = 1.0, Qt::PenStyle style = Qt::SolidLine) const
    {
        QPen p(c, px * scale, style, Qt::FlatCap, Qt::MiterJoin);
        p.setCosmetic(true);
        return p;
    }
};

/*! Maps a model window (y up) onto a target rectangle, uniformly scaled and centered. */
struct Frame {
    QRectF window; ///< model coordinates, top() is the lowest y
    QTransform toScreen;

    Frame(QRectF base, const QRectF &target)
    {
        // Widen or heighten the window toward the target's shape, more downstream than upstream
        // so the barrel runs on; at most half as much again, then the drawing is centered.
        const double baseAspect = base.width() / base.height();
        const double aspect = std::clamp(target.width() / std::max(target.height(), 1.0),
                                         baseAspect / 1.5, baseAspect * 1.5);
        if (aspect > baseAspect) {
            const double extra = base.height() * aspect - base.width();
            base.adjust(-0.35 * extra, 0, 0.65 * extra, 0);
        } else {
            const double extra = base.width() / aspect - base.height();
            base.adjust(0, -0.5 * extra, 0, 0.5 * extra);
        }
        window = base;
        const double s = std::min(target.width() / base.width(), target.height() / base.height());
        toScreen.translate(target.center().x(), target.center().y());
        toScreen.scale(s, -s);
        toScreen.translate(-base.center().x(), -base.center().y());
    }
    double left() const { return window.left(); }
    double right() const { return window.right(); }
    double bottom() const { return window.top(); }
    double top() const { return window.bottom(); }
};

void fill(QPainter &p, const QPolygonF &poly, const QColor &brush, const QPen &pen = Qt::NoPen)
{
    p.setPen(pen);
    p.setBrush(brush);
    p.drawPolygon(poly);
}

void stroke(QPainter &p, const QPolygonF &line, const QPen &pen)
{
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    p.drawPolyline(line);
}

/*! A flow arrow from @p from pointing +x, in model units. */
void flowArrow(QPainter &p, QPointF from, double length, const Ink &ink)
{
    const QPointF tip = from + QPointF(length, 0);
    stroke(p, {from, tip}, ink.pen(ink.accent, 1.2));
    const double h = length * 0.3;
    fill(p, {tip, tip + QPointF(-h, h * 0.55), tip + QPointF(-h, -h * 0.55)}, ink.accent);
}

void paintSection(QPainter &p, const QRectF &rect, const CulvertInletInfo *inlet, const Ink &ink,
                  bool preview)
{
    const Frame f(kSectionWindow, rect);
    p.save();
    p.setClipRect(rect, Qt::IntersectClip);
    p.setTransform(f.toScreen, true);

    if (!inlet) { // no culvert: a plain barrel
        fill(p, QPolygonF(QRectF(f.left(), 0, f.right() - f.left(), 1)), ink.conduit);
        stroke(p, {QPointF(f.left(), 1), QPointF(f.right(), 1)}, ink.pen(ink.line));
        stroke(p, {QPointF(f.left(), 0), QPointF(f.right(), 0)}, ink.pen(ink.line));
        p.restore();
        return;
    }

    const CulvertSectionGeometry g = culvertSectionGeometry(*inlet);
    const double xr = f.right();
    const double t = barrelWall(inlet);
    const bool sunk = !g.depression.isEmpty();
    const QPointF faceInvert = sunk ? QPointF(0, 0) : g.invert.p1();
    // Upward along the barrel's end: vertical, or along a mitered cut.
    const QPointF end = g.crown.p1() - faceInvert;
    const QPointF up = end / end.y();

    // Streambed and the embankment; the barrel is painted over them.
    fill(p, QPolygonF(QRectF(f.left(), f.bottom(), xr - f.left(), -f.bottom())), ink.soil);
    const double toeY = std::min(0.0, g.slope.p1().y());
    fill(p,
         {g.slope.p1(), g.slope.p2(), QPointF(xr, g.slope.p2().y()), QPointF(xr, toeY),
          QPointF(g.slope.p1().x(), toeY)},
         ink.soil);
    if (!g.wall.isEmpty())
        fill(p, g.wall, ink.structure, ink.pen(ink.text));

    // The barrel: inside, then its walls.
    QPolygonF inside{g.crown.p1(), QPointF(xr, g.crown.p2().y())};
    QPolygonF floor;
    if (sunk)
        floor = {QPointF(0, 0), g.depression.at(1), QPointF(xr, g.invert.p1().y())};
    else
        floor = {g.invert.p1(), QPointF(xr, g.invert.p2().y())};
    for (auto it = floor.crbegin(); it != floor.crend(); ++it)
        inside << *it;
    fill(p, inside, ink.conduit);
    if (sunk)
        fill(p, g.depression, blend(ink.conduit, ink.band, 0.6),
             ink.pen(ink.accent, 0.8, Qt::DashLine));

    const bool corrugated = inlet->material == CulvertMaterial::CorrugatedMetal;
    const QLineF crown(g.crown.p1(), QPointF(xr, g.crown.p2().y()));
    fill(p, {crown.p1(), crown.p2(), crown.p2() + QPointF(0, t), crown.p1() + up * t},
         ink.structure);
    QPolygonF floorStrip = floor;
    for (auto it = floor.crbegin(); it != floor.crend(); ++it)
        floorStrip << *it - (it == floor.crend() - 1 ? up * t : QPointF(0, t));
    fill(p, floorStrip, ink.structure);
    const QPen wallPen = ink.pen(ink.line);
    stroke(p, corrugated ? waved(crown, 0.025, 0.1) : QPolygonF{crown.p1(), crown.p2()}, wallPen);
    stroke(p, {crown.p1() + up * t, crown.p2() + QPointF(0, t)}, wallPen);
    if (corrugated && !sunk)
        stroke(p, waved(QLineF(floor.first(), floor.last()), 0.025, 0.1), wallPen);
    else
        stroke(p, floor, wallPen);
    QPolygonF floorBottom;
    for (const QPointF &q : floor)
        floorBottom << q - QPointF(0, t);
    floorBottom.first() = floor.first() - up * t;
    stroke(p, floorBottom, wallPen);
    if (g.wall.isEmpty()) // the barrel's end
        stroke(p, {floor.first() - up * t, crown.p1() + up * t}, wallPen);

    // The edge: cut from the wall at the crown and, unless only the top is treated, the invert.
    if (!g.edgeDetail.isEmpty()) {
        const QColor detail = inlet->edge == CulvertEdge::ThickWall ? ink.structure : ink.conduit;
        fill(p, g.edgeDetail, detail, ink.pen(ink.text));
        if (!inlet->topBevel) {
            QPolygonF mirrored;
            const double y0 = g.crown.p1().y() + faceInvert.y();
            const double dx = faceInvert.x() - g.crown.p1().x();
            for (const QPointF &q : g.edgeDetail)
                mirrored << QPointF(q.x() + dx, y0 - q.y());
            fill(p, mirrored, detail, ink.pen(ink.text));
        }
    }

    // The fill slope; a projecting barrel passes through it.
    QPointF slopeFrom = g.slope.p1();
    if (g.wall.isEmpty() && inlet->end != CulvertEnd::Mitered)
        slopeFrom = g.slope.pointAt((g.crown.p1().y() + t - g.slope.p1().y()) / g.slope.dy());
    stroke(p, {slopeFrom, g.slope.p2()}, ink.pen(ink.text));
    stroke(p, {QPointF(f.left(), 0), QPointF(std::min(g.slope.p1().x(), 0.0), 0)},
           ink.pen(ink.text, 0.8));
    if (preview)
        flowArrow(p, QPointF(f.left() + 0.12, 0.5), 0.45, ink);
    p.restore();
}

void paintPlan(QPainter &p, const QRectF &rect, const CulvertInletInfo *inlet, const Ink &ink,
               bool preview)
{
    const Frame f(kPlanWindow, rect);
    p.save();
    p.setClipRect(rect, Qt::IntersectClip);
    p.setTransform(f.toScreen, true);

    if (!inlet) {
        fill(p, QPolygonF(QRectF(f.left(), -0.5, f.right() - f.left(), 1)), ink.conduit);
        stroke(p, {QPointF(f.left(), 0.5), QPointF(f.right(), 0.5)}, ink.pen(ink.line));
        stroke(p, {QPointF(f.left(), -0.5), QPointF(f.right(), -0.5)}, ink.pen(ink.line));
        p.restore();
        return;
    }

    const CulvertPlanGeometry g = culvertPlanGeometry(*inlet);
    const bool tapered = isTapered(*inlet);
    const bool wings = inlet->end == CulvertEnd::FlaredWingwalls;
    const double skew = qDegreesToRadians(inlet->skewToDeg);
    const double xr = f.right(), yt = f.top(), yb = f.bottom();

    // The embankment, bounded upstream by the headwall line, the wingwalls or the fill's toe.
    QPolygonF soil;
    if (wings) {
        soil << QPointF(g.walls[0].p2().x(), yt) << g.walls[0].p2() << g.walls[0].p1()
             << g.walls[1].p1() << g.walls[1].p2() << QPointF(g.walls[1].p2().x(), yb);
    } else if (!g.headwall.isNull()) {
        const double tan = std::tan(skew);
        soil << QPointF(yt * tan, yt) << QPointF(yb * tan, yb);
    } else {
        // The plan is cut at mid-height: the fill slope is there.
        const QLineF slope = culvertSectionGeometry(*inlet).slope;
        const double x = slope.p1().x() + (0.5 - slope.p1().y()) * kSlopeRun;
        soil << QPointF(x, yt) << QPointF(x, yb);
    }
    soil << QPointF(xr, yb) << QPointF(xr, yt);
    fill(p, soil, ink.soil);

    // The barrel and a tapered inlet's body, cut at mid-height.
    const bool corrugated = inlet->material == CulvertMaterial::CorrugatedMetal;
    const QLineF left(g.barrelLeft.p1(), QPointF(xr, 0.5));
    const QLineF right(g.barrelRight.p1(), QPointF(xr, -0.5));
    fill(p, {left.p1(), left.p2(), right.p2(), right.p1()}, ink.conduit);
    if (tapered)
        fill(p, {g.walls[0].p1(), g.walls[0].p2(), g.walls[1].p2(), g.walls[1].p1()}, ink.conduit);
    const QPen wallPen = ink.pen(ink.line);
    for (const QLineF &side : {left, right})
        stroke(p, corrugated ? waved(side, 0.025, 0.1) : QPolygonF{side.p1(), side.p2()}, wallPen);
    if (g.headwall.isNull() && !tapered) { // the barrel's end, its wall thickness
        const double t = barrelWall(inlet);
        stroke(p, {left.p1() + QPointF(0, t), right.p1() - QPointF(0, t)}, wallPen);
    }

    // The headwall, either side of the opening.
    if (!g.headwall.isNull()) {
        const QPointF along = (g.headwall.p2() - g.headwall.p1()) / g.headwall.length();
        const double open = tapered ? faceHalfWidth(*inlet) : 0.5 / std::cos(skew);
        const double half = g.headwall.length() / 2;
        const QPointF w(kWallThickness, 0);
        for (double side : {-1.0, 1.0}) {
            const QPointF a = along * (side * open), b = along * (side * half);
            fill(p, {a, b, b + w, a + w}, ink.structure, ink.pen(ink.text));
        }
        if (inlet->skewFromDeg != inlet->skewToDeg) { // a skew range: its other bound
            const double s0 = qDegreesToRadians(inlet->skewFromDeg);
            const QPointF d(std::sin(s0), std::cos(s0));
            stroke(p, {-d * half, d * half}, ink.pen(ink.accent, 1.0, Qt::DashLine));
        }
        // Edge treatments at the opening's sides (a top-only treatment is not cut here).
        if (!inlet->topBevel) {
            const QPolygonF cut = edgeDetailAt(*inlet, QPointF(0, 0));
            if (!cut.isEmpty() && inlet->edge != CulvertEdge::ThickWall)
                for (double side : {-1.0, 1.0}) {
                    const QPointF at = along * (side * open);
                    QPolygonF c;
                    for (const QPointF &q : cut)
                        c << at + QPointF(q.x(), side * q.y());
                    fill(p, c, ink.conduit, ink.pen(ink.text));
                }
        }
    }

    // Wingwalls or tapered side walls, and a flare's other bound.
    QPainterPathStroker thick;
    thick.setWidth(0.1);
    thick.setCapStyle(Qt::FlatCap);
    for (const QLineF &wall : g.walls) {
        QPainterPath path(wall.p1());
        path.lineTo(wall.p2());
        p.setPen(ink.pen(ink.text));
        p.setBrush(ink.structure);
        p.drawPath(thick.createStroke(path));
        if (inlet->roughThroat)
            stroke(p, waved(wall, 0.04, 0.12, true), ink.pen(ink.accent));
    }
    for (const QLineF &wall : g.altWalls)
        stroke(p, {wall.p1(), wall.p2()}, ink.pen(ink.accent, 1.0, Qt::DashLine));
    if (inlet->flare == CulvertFlare::Range && g.altWalls.size() == g.walls.size()) {
        for (size_t k = 0; k < g.walls.size(); ++k) { // the range between the bounds
            const QLineF a = g.walls[k], b = g.altWalls[k];
            const double a0 = std::atan2(a.dy(), a.dx()), a1 = std::atan2(b.dy(), b.dx());
            QPolygonF arc;
            for (int n = 0; n <= 12; ++n) {
                const double t = a0 + (a1 - a0) * n / 12.0;
                arc << a.p1() + QPointF(std::cos(t), std::sin(t)) * (kWingLength * 0.6);
            }
            stroke(p, arc, ink.pen(ink.accent, 0.8));
        }
    }

    // The control section of a tapered inlet.
    if (tapered) {
        const double x = throatControl(*inlet) ? kThroatX : -0.05;
        const double h = throatControl(*inlet) ? 0.5 : faceHalfWidth(*inlet);
        stroke(p, {QPointF(x, h), QPointF(x, -h)}, ink.pen(ink.accent, 1.4, Qt::DashLine));
    }
    if (preview)
        flowArrow(p, QPointF(f.left() + 0.12, 0), 0.45, ink);
    p.restore();
}

void paintFront(QPainter &p, const QRectF &rect, const CulvertInletInfo *inlet, const Ink &ink,
                const QPolygonF &barrelOutline, QRectF *openingOut = nullptr)
{
    const Frame f(kFrontWindow, rect);
    p.save();
    p.setClipRect(rect, Qt::IntersectClip);
    p.setTransform(f.toScreen, true);

    QPolygonF barrel = barrelOutline.size() >= 3 ? normalizedOutline(barrelOutline) : QPolygonF();
    if (barrel.size() < 3)
        barrel = frontBarrel(inlet ? inlet->barrel : CulvertBarrel::Circular);
    const bool onFloor = inlet && inlet->barrel == CulvertBarrel::Arch && barrelOutline.isEmpty();

    // Streambed.
    fill(p, QPolygonF(QRectF(f.left(), f.bottom(), f.right() - f.left(), -f.bottom())), ink.soil);
    if (!inlet) {
        fill(p, barrel, ink.conduit, ink.pen(ink.line));
        p.restore();
        if (openingOut)
            *openingOut = f.toScreen.map(barrel).boundingRect();
        return;
    }

    const bool tapered = isTapered(*inlet);
    QPolygonF opening = barrel;
    if (tapered)
        opening = inlet->barrel == CulvertBarrel::Circular
                      ? ellipseArc({0, 0.55}, 0.85, 0.55, 0, 2 * M_PI)
                      : QPolygonF(QRectF(-0.95, 0, 1.9, 1));
    const QRectF ob = opening.boundingRect();
    const double w = ob.width() / 2;

    // What surrounds the opening: a headwall (with wingwalls) under the fill, or the fill's face.
    fill(p, QPolygonF(QRectF(f.left(), 0, f.right() - f.left(), f.top())), ink.soil);
    if (hasHeadwall(*inlet)) {
        const bool wings = inlet->end == CulvertEnd::FlaredWingwalls;
        const double hw = w + (wings ? 0.12 : 0.3);
        if (wings)
            for (double side : {-1.0, 1.0})
                fill(p,
                     {QPointF(side * hw, kHeadwallTop), QPointF(side * f.right(), 0.3),
                      QPointF(side * f.right(), kFooting), QPointF(side * hw, kFooting)},
                     blend(ink.structure, ink.soil, 0.35), ink.pen(ink.text, 0.8));
        fill(p, QPolygonF(QRectF(-hw, kFooting, 2 * hw, kHeadwallTop - kFooting)), ink.structure,
             ink.pen(ink.text));
    } else {
        fill(p, grown(opening, barrelWall(inlet) * 1.2, onFloor), ink.structure, ink.pen(ink.text));
    }

    // The edge treatment around the opening, or along its top only.
    double band = 0;
    switch (inlet->edge) {
    case CulvertEdge::Bevel:
        band = 0.2 * std::tan(qDegreesToRadians(bevelAngle(*inlet))) * 0.6;
        break;
    case CulvertEdge::Chamfer:
        band = 0.05;
        break;
    case CulvertEdge::ThickWall:
        band = 0.16;
        break;
    default:
        break;
    }
    if (band > 0) {
        const QColor bandColor = inlet->edge == CulvertEdge::ThickWall ? ink.structure : ink.band;
        if (inlet->topBevel)
            fill(p,
                 {QPointF(-w, ob.bottom()), QPointF(w, ob.bottom()),
                  QPointF(w + band, ob.bottom() + band), QPointF(-w - band, ob.bottom() + band)},
                 bandColor, ink.pen(ink.text, 0.8));
        else
            fill(p, grown(opening, band, onFloor), bandColor, ink.pen(ink.text, 0.8));
    }
    fill(p, opening, ink.conduit, ink.pen(ink.line));
    if (inlet->edge == CulvertEdge::Groove) { // the groove's recess, just outside the opening
        QPolygonF recess = grown(opening, 0.05, onFloor);
        recess << recess.first();
        stroke(p, recess, ink.pen(ink.text, 0.8));
    }
    if (inlet->material == CulvertMaterial::CorrugatedMetal) { // corrugations
        const QPointF c = onFloor ? QPointF(0, 0) : ob.center();
        for (int k = 0; k < opening.size(); k += std::max(1, int(opening.size()) / 24)) {
            const QPointF q = opening.at(k);
            const QPointF out = q - c;
            const double len = std::hypot(out.x(), out.y());
            if (len > 0 && (!onFloor || q.y() > 0.02))
                stroke(p, {q, q + out / len * 0.07}, ink.pen(ink.line, 0.8));
        }
    }
    if (onFloor)
        stroke(p, {QPointF(-0.8, 0), QPointF(0.8, 0)}, ink.pen(ink.text, 0.8));
    QPolygonF throat;
    if (tapered) { // the barrel behind the face
        const QRectF bb = barrel.boundingRect();
        const double s = std::min(0.8 * ob.width() / bb.width(), 0.8 * ob.height() / bb.height());
        for (const QPointF &q : barrel)
            throat << QPointF(q.x() * s, ob.top() + (q.y() - bb.top()) * s);
        throat << throat.first();
        stroke(p, throat, ink.pen(ink.accent, 1.0, Qt::DashLine));
    }
    p.restore();
    if (openingOut)
        *openingOut = f.toScreen.map(tapered ? throat : opening).boundingRect();
}

void paintView(QPainter &p, const QRectF &rect, const CulvertInletInfo *inlet, CulvertView view,
               const Ink &ink, const QPolygonF &barrelOutline, bool preview)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    switch (view) {
    case CulvertView::Section:
        paintSection(p, rect, inlet, ink, preview);
        break;
    case CulvertView::Plan:
        paintPlan(p, rect, inlet, ink, preview);
        break;
    case CulvertView::Front:
        paintFront(p, rect, inlet, ink, barrelOutline);
        break;
    }
    p.restore();
}

// --- Preview captions ---------------------------------------------------------------------------

QString deg(double v)
{
    return QString::number(v, 'g', 3) + QChar(0x00B0);
}

QString frontCaption(const CulvertInletInfo *i)
{
    if (!i)
        return tr("No inlet control");
    QString barrel;
    switch (i->barrel) {
    case CulvertBarrel::Circular:
        barrel = tr("Circular barrel");
        break;
    case CulvertBarrel::Box:
        barrel = tr("Box barrel");
        break;
    case CulvertBarrel::HorizontalEllipse:
        barrel = tr("Horizontal ellipse");
        break;
    case CulvertBarrel::VerticalEllipse:
        barrel = tr("Vertical ellipse");
        break;
    case CulvertBarrel::PipeArch:
        barrel = tr("Pipe arch");
        break;
    case CulvertBarrel::Arch:
        barrel = tr("Arch");
        break;
    }
    if (i->material == CulvertMaterial::CorrugatedMetal)
        barrel += tr(", corrugated metal");
    if (isTapered(*i))
        barrel +=
            i->barrel == CulvertBarrel::Circular ? tr(", elliptical face") : tr(", enlarged face");
    return barrel;
}

QString planCaption(const CulvertInletInfo *i)
{
    if (!i)
        return tr("Barrel only");
    QString s;
    switch (i->end) {
    case CulvertEnd::Headwall:
        s = tr("Square headwall");
        break;
    case CulvertEnd::Projecting:
        s = tr("Barrel projecting from the fill");
        break;
    case CulvertEnd::Mitered:
        s = tr("Barrel mitered to the fill slope");
        break;
    case CulvertEnd::FlaredWingwalls:
        switch (i->flare) {
        case CulvertFlare::Range:
            s = tr("Wingwalls flared %1 to %2").arg(deg(i->flareFromDeg), deg(i->flareToDeg));
            break;
        case CulvertFlare::Either:
            s = tr("Wingwalls flared %1 or %2").arg(deg(i->flareFromDeg), deg(i->flareToDeg));
            break;
        default:
            s = i->flareFromDeg == 0 ? tr("Straight wingwalls (0%1)").arg(QChar(0x00B0))
                                     : tr("Wingwalls flared %1").arg(deg(i->flareFromDeg));
            break;
        }
        if (i->offsetWingwalls)
            s += tr(", offset");
        break;
    case CulvertEnd::SkewedHeadwall:
        s = i->skewFromDeg == i->skewToDeg
                ? tr("Headwall skewed %1").arg(deg(i->skewToDeg))
                : tr("Headwall skewed %1 to %2").arg(deg(i->skewFromDeg), deg(i->skewToDeg));
        break;
    case CulvertEnd::TaperedThroat:
    case CulvertEnd::SideTapered:
    case CulvertEnd::SlopeTapered:
        s = throatControl(*i) ? tr("Tapered side walls, throat control")
                              : tr("Tapered side walls, face control");
        if (i->roughThroat)
            s += tr(", rough throat");
        break;
    }
    if (i->end == CulvertEnd::FlaredWingwalls && i->skewToDeg > 0)
        s += tr(", headwall skewed %1").arg(deg(i->skewToDeg));
    return s;
}

QString sectionCaption(const CulvertInletInfo *i)
{
    if (!i)
        return tr("Barrel without an inlet");
    QString s;
    switch (i->edge) {
    case CulvertEdge::Square:
        s = tr("Square edge");
        break;
    case CulvertEdge::Groove:
        s = tr("Groove end");
        break;
    case CulvertEdge::Bevel:
        s = tr("Bevel %1").arg(deg(bevelAngle(*i)));
        break;
    case CulvertEdge::Chamfer:
        s = tr("Chamfer");
        break;
    case CulvertEdge::ThinWall:
        s = tr("Thin wall");
        break;
    case CulvertEdge::ThickWall:
        s = tr("Thick wall");
        break;
    }
    if (i->topBevel)
        s += tr(" at the top edge");
    if (i->end == CulvertEnd::SlopeTapered)
        s += tr(", throat depressed below the streambed");
    return s;
}

/*! Draws @p title and @p detail at the top of @p rect; returns what is left below them. */
QRectF caption(QPainter &p, const QRectF &rect, const QString &title, const QString &detail,
               const Ink &ink)
{
    QFont bold = p.font();
    bold.setBold(true);
    const QFontMetricsF fm(bold);
    p.save();
    p.setFont(bold);
    p.setPen(ink.text);
    const double tw = fm.horizontalAdvance(title + QLatin1Char(' '));
    p.drawText(QRectF(rect.left(), rect.top(), tw, fm.height()), Qt::AlignLeft | Qt::AlignVCenter,
               title);
    p.restore();
    p.save();
    p.setPen(ink.muted);
    const QRectF rest(rect.left() + tw + 6, rect.top(), rect.width() - tw - 6, fm.height());
    p.drawText(rest, Qt::AlignLeft | Qt::AlignVCenter,
               QFontMetricsF(p.font()).elidedText(detail, Qt::ElideRight, rest.width()));
    p.restore();
    return rect.adjusted(0, fm.height() + 6, 0, 0);
}

} // namespace

// --- Public API ---------------------------------------------------------------------------------

CulvertView culvertTileView(const CulvertInletInfo &inlet)
{
    switch (inlet.end) {
    case CulvertEnd::FlaredWingwalls:
    case CulvertEnd::SkewedHeadwall:
    case CulvertEnd::SideTapered:
    case CulvertEnd::TaperedThroat:
        return CulvertView::Plan;
    default:
        return CulvertView::Section;
    }
}

CulvertPlanGeometry culvertPlanGeometry(const CulvertInletInfo &inlet)
{
    CulvertPlanGeometry g;
    const double right = kPlanWindow.right();
    if (isTapered(inlet)) {
        const double hf = faceHalfWidth(inlet);
        if (hasHeadwall(inlet))
            g.headwall = QLineF(0, -(hf + 0.3), 0, hf + 0.3);
        g.walls = {QLineF(0, hf, kThroatX, 0.5), QLineF(0, -hf, kThroatX, -0.5)};
        g.barrelLeft = QLineF(kThroatX, 0.5, right, 0.5);
        g.barrelRight = QLineF(kThroatX, -0.5, right, -0.5);
        return g;
    }
    // The barrel's side walls meet the face where it crosses them: on a skewed headwall, the face
    // line x = y tan(skew).
    const double skew = qDegreesToRadians(inlet.skewToDeg);
    const double tan = std::tan(skew);
    g.barrelLeft = QLineF(0.5 * tan, 0.5, right, 0.5);
    g.barrelRight = QLineF(-0.5 * tan, -0.5, right, -0.5);
    if (!hasHeadwall(inlet))
        return g;

    const bool wings = inlet.end == CulvertEnd::FlaredWingwalls;
    const double start = 0.5 + (inlet.offsetWingwalls ? kWingOffset : 0.0);
    const double half = wings ? start + 0.1 : 0.5 / std::cos(skew) + 0.45;
    const QPointF along(std::sin(skew), std::cos(skew));
    g.headwall = QLineF(-along * half, along * half);
    if (!wings)
        return g;
    const auto wingwalls = [&](double flareDeg) {
        const double a = qDegreesToRadians(flareDeg);
        std::vector<QLineF> out;
        for (double side : {1.0, -1.0}) {
            const QPointF from(side * start * tan, side * start);
            out.emplace_back(from, from + QPointF(-std::cos(a), side * std::sin(a)) * kWingLength);
        }
        return out;
    };
    g.walls = wingwalls(inlet.flareFromDeg);
    if (inlet.flare == CulvertFlare::Range || inlet.flare == CulvertFlare::Either)
        g.altWalls = wingwalls(inlet.flareToDeg);
    return g;
}

CulvertSectionGeometry culvertSectionGeometry(const CulvertInletInfo &inlet)
{
    CulvertSectionGeometry g;
    const double right = kSectionWindow.right();
    const auto slopeFrom = [](QPointF toe) {
        return QLineF(toe, toe + QPointF((kSlopeTop - toe.y()) * kSlopeRun, kSlopeTop - toe.y()));
    };
    g.crown = QLineF(0, 1, right, 1);
    g.invert = QLineF(0, 0, right, 0);
    switch (inlet.end) {
    case CulvertEnd::Projecting:
        g.slope = slopeFrom({0.35, 0});
        break;
    case CulvertEnd::Mitered: // cut along the slope, which runs through the barrel's end
        g.slope = slopeFrom({-0.15 * kSlopeRun, -0.15});
        g.crown.setP1({kSlopeRun, 1});
        break;
    default:
        if (hasHeadwall(inlet)) {
            g.wall = QPolygonF(QRectF(0, kFooting, kWallThickness, kHeadwallTop - kFooting));
            g.slope = slopeFrom({kWallThickness, kHeadwallTop});
        } else {
            g.slope = slopeFrom({0.35, 0});
        }
        if (inlet.end == CulvertEnd::SlopeTapered) {
            g.invert = QLineF(kThroatX, -kFall, right, -kFall);
            g.depression = {QPointF(0, 0), QPointF(kBendX, -kFall), QPointF(kThroatX, -kFall),
                            QPointF(kThroatX, 0)};
        }
        break;
    }
    g.edgeDetail = edgeDetailAt(inlet, g.crown.p1());
    return g;
}

void paintCulvertView(QPainter &p, const QRectF &rect, const CulvertInletInfo &inlet,
                      CulvertView view, const QPalette &palette, const QPolygonF &barrelOutline)
{
    const Ink ink(palette, false, std::clamp(rect.height() / 80.0, 1.0, 1.8));
    paintView(p, rect, &inlet, view, ink, barrelOutline, false);
}

CulvertPreviewLayout culvertPreviewLayout(const QRectF &rect)
{
    const QRectF r = rect.adjusted(1, 1, -1, -1);
    const double gap = 14;
    const double topHeight = (r.height() - gap) * 0.5;
    CulvertPreviewLayout layout;
    layout.front = QRectF(r.left(), r.top(), (r.width() - gap) * 0.4, topHeight);
    layout.plan = QRectF(layout.front.right() + gap, r.top(),
                         r.right() - layout.front.right() - gap, topHeight);
    const double sectionTop = r.top() + topHeight + gap;
    layout.section = QRectF(r.left(), sectionTop, r.width(), r.bottom() - sectionTop);
    return layout;
}

void paintCulvertPreview(QPainter &p, const QRectF &rect, const CulvertInletInfo *inlet,
                         const QPalette &palette, const CulvertPreviewLabels &labels,
                         const QPolygonF &barrelOutline)
{
    const Ink ink(palette, inlet == nullptr, 1.5);
    const CulvertPreviewLayout layout = culvertPreviewLayout(rect);
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    // Front, with the barrel's rise to its left and span below it.
    QRectF front = caption(p, layout.front, tr("Front"), frontCaption(inlet), ink);
    const QFontMetricsF fm(p.font());
    const double riseWidth = labels.rise.isEmpty() ? 0 : fm.horizontalAdvance(labels.rise) + 14;
    const double spanHeight = labels.span.isEmpty() ? 0 : fm.height() + 8;
    const QRectF drawing = front.adjusted(riseWidth, 0, 0, -spanHeight);
    QRectF opening;
    paintFront(p, drawing, inlet, ink, barrelOutline, &opening);
    p.setPen(ink.pen(ink.muted, 0.7));
    if (!labels.rise.isEmpty()) {
        const double x = std::max(drawing.left() + 2, opening.left() - 10);
        p.drawLine(QPointF(x, opening.top()), QPointF(x, opening.bottom()));
        p.drawLine(QPointF(x - 3, opening.top()), QPointF(opening.left(), opening.top()));
        p.drawLine(QPointF(x - 3, opening.bottom()), QPointF(opening.left(), opening.bottom()));
        p.drawLine(QPointF(front.left() + riseWidth - 4, opening.center().y()),
                   QPointF(x, opening.center().y()));
        p.setPen(ink.text);
        p.drawText(QRectF(front.left(), opening.center().y() - fm.height() / 2, riseWidth - 2,
                          fm.height()),
                   Qt::AlignRight | Qt::AlignVCenter, labels.rise);
    }
    p.setPen(ink.pen(ink.muted, 0.7));
    if (!labels.span.isEmpty()) {
        const double y = std::min(drawing.bottom() - 2, opening.bottom() + 10);
        p.drawLine(QPointF(opening.left(), y), QPointF(opening.right(), y));
        p.drawLine(QPointF(opening.left(), y + 3), QPointF(opening.left(), opening.bottom()));
        p.drawLine(QPointF(opening.right(), y + 3), QPointF(opening.right(), opening.bottom()));
        p.setPen(ink.text);
        p.drawLine(QPointF(opening.center().x(), y),
                   QPointF(opening.center().x(), drawing.bottom()));
        p.drawText(QRectF(opening.center().x() - drawing.width() / 2, drawing.bottom() + 2,
                          drawing.width(), fm.height()),
                   Qt::AlignHCenter | Qt::AlignTop, labels.span);
    }

    paintPlan(p, caption(p, layout.plan, tr("Plan"), planCaption(inlet), ink), inlet, ink, true);
    paintSection(p, caption(p, layout.section, tr("Section"), sectionCaption(inlet), ink), inlet,
                 ink, true);
    p.restore();
}

QIcon culvertCodeIcon(int code, const QSize &size, const QPalette &palette)
{
    const QSize sz = size.isValid() && !size.isEmpty() ? size : QSize(112, 84);
    const QString key = QStringLiteral("swmmvis.culverticon.%1.%2x%3.%4.%5.%6.%7")
                            .arg(code)
                            .arg(sz.width())
                            .arg(sz.height())
                            .arg(palette.color(QPalette::WindowText).rgba())
                            .arg(palette.color(QPalette::Base).rgba())
                            .arg(palette.color(QPalette::Accent).rgba())
                            .arg(palette.color(QPalette::Mid).rgba());
    QPixmap cached;
    if (QPixmapCache::find(key, &cached))
        return QIcon(cached);

    const CulvertInletInfo *inlet = culvertInlet(code);
    constexpr qreal kDpr = 2.0; // crisp on HiDPI, downscaled cleanly on 1x
    QPixmap pm(sz * kDpr);
    pm.setDevicePixelRatio(kDpr);
    pm.fill(Qt::transparent);
    {
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing, true);
        const Ink ink(palette, inlet == nullptr, 1.0);
        // The view that tells the family's variants apart, and the barrel's face beside it.
        const QRectF r = QRectF(QPointF(0, 0), QSizeF(sz)).adjusted(3, 3, -3, -3);
        const double frontWidth = r.width() * 0.34;
        const QRectF main(r.left(), r.top(), r.width() - frontWidth - 3, r.height());
        const QRectF face(r.right() - frontWidth, r.center().y() - r.height() * 0.3, frontWidth,
                          r.height() * 0.6);
        const CulvertView view = inlet ? culvertTileView(*inlet) : CulvertView::Section;
        QPainterPath clip;
        clip.addRoundedRect(main, 4, 4);
        p.save();
        p.setClipPath(clip);
        paintView(p, main, inlet, view, ink, {}, false);
        p.restore();
        paintView(p, face, inlet, CulvertView::Front, ink, {}, false);
    } // finish painting before the pixmap is copied into the icon
    QPixmapCache::insert(key, pm);
    return QIcon(pm);
}

} // namespace openswmmvis::sectionview
