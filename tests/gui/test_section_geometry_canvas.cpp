/**
 * @file      test_section_geometry_canvas.cpp
 * @brief     Section geometry editor canvas (issue #15, Phase 3): geometry helpers, snapping,
 *            the canvas's view, drags, insert, selection and keys, and the depth scrubber.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Rendered canvases are written as PNGs to SECTION_CANVAS_OUT (tests/output/section_geometry_canvas)
 * for review.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "sectiongeometry/sectiongeometryprovider.h"
#include "ui/sectionview/parametricsection.h"
#include "ui/sectionview/sectiondepthscrubber.h"
#include "ui/sectionview/sectiondiagram.h"
#include "ui/sectionview/sectiongeometrycanvas.h"
#include "ui/sectionview/sectiongeometrysnap.h"
#include "ui/sectionview/sectionpoints.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"

#include <QDir>
#include <QDoubleSpinBox>
#include <QImage>
#include <QItemSelectionModel>
#include <QPainter>
#include <QLabel>
#include <QSignalSpy>
#include <QSlider>
#include <QStandardItemModel>
#include <QTest>
#include <QUndoStack>
#include <QWheelEvent>

#include <openswmm/engine/openswmm_links.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace sg = openswmmvis::sectiongeometry;
using openswmmvis::sectiongeometry::SectionFullProperties;
using openswmmvis::sectiongeometry::SectionGeometryProvider;
using openswmmvis::sectiongeometry::SectionVertex;
using openswmmvis::sectionview::SectionDepthScrubber;
using openswmmvis::sectionview::SectionGeometryCanvas;
using openswmmvis::sectionview::SectionSnapOptions;
using openswmmvis::sectionview::snapVertexPosition;

namespace
{

constexpr double kPi = 3.14159265358979323846;
const double kQuarterBulge = std::tan(kPi / 8.0);

QVector<SectionVertex> square(double s = 1.0)
{
    return {{0.0, 0.0, 0.0}, {s, 0.0, 0.0}, {s, s, 0.0}, {0.0, s, 0.0}};
}

QVector<SectionVertex> circle4(double r)
{
    return {{r, 0.0, kQuarterBulge},
            {0.0, r, kQuarterBulge},
            {-r, 0.0, kQuarterBulge},
            {0.0, -r, kQuarterBulge}};
}

QVector<SectionVertex> channel()
{
    return {{-2.4, 4.8, 0.0}, {-2.4, 0.0, 0.0}, {2.4, 0.0, 0.0}, {2.4, 4.8, 0.0}};
}

QVector<SectionVertex> bowTie()
{
    return {{0.0, 0.0, 0.0}, {1.0, 1.0, 0.0}, {1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}};
}

bool close(double a, double b, double tol = 1e-9)
{
    return std::abs(a - b) <= tol * std::max({1.0, std::abs(a), std::abs(b)});
}

bool closePt(const QPointF &a, const QPointF &b, double tol = 1e-9)
{
    return close(a.x(), b.x(), tol) && close(a.y(), b.y(), tol);
}

void mouse(QWidget *w, QEvent::Type type, const QPointF &pos, Qt::MouseButton button,
           Qt::MouseButtons buttons, Qt::KeyboardModifiers mods = Qt::NoModifier)
{
    QMouseEvent ev(type, pos, w->mapToGlobal(pos), button, buttons, mods);
    QCoreApplication::sendEvent(w, &ev);
}

/*! Press at \p from (no modifiers), move through the midpoint to \p to with \p mods, release. */
void dragTo(QWidget *w, const QPointF &from, const QPointF &to,
            Qt::KeyboardModifiers mods = Qt::NoModifier)
{
    mouse(w, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
    mouse(w, QEvent::MouseMove, (from + to) / 2.0, Qt::NoButton, Qt::LeftButton, mods);
    mouse(w, QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton, mods);
    mouse(w, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton, mods);
}

void click(QWidget *w, const QPointF &at, Qt::KeyboardModifiers mods = Qt::NoModifier)
{
    mouse(w, QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton, mods);
    mouse(w, QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoButton, mods);
}

void doubleClick(QWidget *w, const QPointF &at, Qt::MouseButton b = Qt::LeftButton)
{
    mouse(w, QEvent::MouseButtonPress, at, b, b);
    mouse(w, QEvent::MouseButtonRelease, at, b, Qt::NoButton);
    mouse(w, QEvent::MouseButtonDblClick, at, b, b);
    mouse(w, QEvent::MouseButtonRelease, at, b, Qt::NoButton);
}

/*! A 400 x 400 canvas on \p p, fitted, with every snap off unless asked. */
void setUp(SectionGeometryCanvas &c, SectionGeometryProvider *p, QUndoStack *stack,
           bool snapping = false)
{
    c.resize(400, 400);
    c.setProvider(p);
    c.setUndoStack(stack);
    c.setSnapToGrid(snapping);
    c.setSnapToVertices(snapping);
    c.setSnapToAngles(snapping);
    c.show();
    c.zoomToExtents();
}

/*! True when some pixel within \p radius of \p at (widget pixels) is within \p tol levels of
 *  \p want on every channel: antialiased strokes rarely land on a color exactly. */
bool colorNear(const QImage &img, const QPointF &at, const QColor &want, int radius = 1,
               int tol = 40)
{
    const qreal dpr = img.devicePixelRatio();
    const QPoint c = (at * dpr).toPoint();
    for (int dy = -radius; dy <= radius; ++dy)
        for (int dx = -radius; dx <= radius; ++dx) {
            const QPoint q = c + QPoint(dx, dy);
            if (!img.rect().contains(q))
                continue;
            const QColor got = img.pixelColor(q);
            if (std::abs(got.red() - want.red()) <= tol &&
                std::abs(got.green() - want.green()) <= tol &&
                std::abs(got.blue() - want.blue()) <= tol)
                return true;
        }
    return false;
}

/*! Pixels in \p region (widget pixels) within \p tol levels of \p want on every channel. */
int countNear(const QImage &img, const QRectF &region, const QColor &want, int tol = 40)
{
    const qreal dpr = img.devicePixelRatio();
    const QRect r = QRectF(region.topLeft() * dpr, region.size() * dpr).toRect() & img.rect();
    int count = 0;
    for (int y = r.top(); y <= r.bottom(); ++y)
        for (int x = r.left(); x <= r.right(); ++x) {
            const QColor got = img.pixelColor(x, y);
            count += std::abs(got.red() - want.red()) <= tol &&
                     std::abs(got.green() - want.green()) <= tol &&
                     std::abs(got.blue() - want.blue()) <= tol;
        }
    return count;
}

QString outDir()
{
#ifdef SECTION_CANVAS_OUT
    return QStringLiteral(SECTION_CANVAS_OUT);
#else
    return {};
#endif
}

/*! A point source with rules of its own: a wall of three vertices, bottom to top, whose depths
 *  stay in order (a dragged vertex is held between its neighbors), drawn closed with its mirror
 *  image, refusing an insert when asked. Its edits are commands named "fake ...". */
class FakePoints : public openswmmvis::sectionview::SectionPoints
{
public:
    QVector<SectionVertex> pts{{0.5, 0.0, 0.0}, {1.5, 1.0, 0.0}, {2.0, 3.0, 0.0}};
    bool refuseInsert = false;
    bool refuseMove = false;
    int bulgeCalls = 0;
    QVector<Marker> fakeMarkers; ///< none unless a test gives some
    QVector<Dimension> fakeDimensions;
    int markerCalls = 0;
    int dimensionCalls = 0;

    QVector<SectionVertex> vertices() const override { return pts; }
    QVector<Marker> markers() const override { return fakeMarkers; }
    QVector<Dimension> dimensions() const override { return fakeDimensions; }
    void setMarkerLive(int, double) override { ++markerCalls; }
    void setDimensionLive(int, const QPointF &) override { ++dimensionCalls; }
    QVector<SectionVertex> boundary() const override
    {
        QVector<SectionVertex> b = pts;
        for (int i = int(pts.size()) - 1; i >= 0; --i)
            b.append({-pts[i].x, pts[i].y, 0.0});
        return b;
    }
    bool isOpen() const override { return false; }
    int editableElements() const override { return int(pts.size()) - 1; }
    void setVertexLive(int i, const QPointF &at) override
    {
        const double lo = i > 0 ? pts[i - 1].y + 0.01 : -1e9;
        const double hi = i + 1 < pts.size() ? pts[i + 1].y - 0.01 : 1e9;
        pts[i] = {at.x(), std::clamp(at.y(), lo, hi), 0.0};
        emit pointsChanged();
    }
    void setBulgeLive(int, double) override { ++bulgeCalls; }
    QUndoCommand *moveCommand(int i, const QPointF &from, const QPointF &to) override
    {
        if (refuseMove)
            return nullptr;
        QVector<SectionVertex> before = pts, after = pts;
        before[i] = {from.x(), from.y(), 0.0};
        after[i] = {to.x(), to.y(), 0.0};
        return command(QStringLiteral("fake move"), before, after, false);
    }
    QUndoCommand *nudgeCommand(const QVector<int> &indices, const QPointF &by) override
    {
        QVector<SectionVertex> after = pts;
        for (int i : indices) {
            after[i].x += by.x();
            after[i].y += by.y();
        }
        return command(QStringLiteral("fake nudge"), pts, after, false);
    }
    QUndoCommand *insertCommand(int element, const QPointF &at) override
    {
        if (refuseInsert)
            return nullptr;
        QVector<SectionVertex> after = pts;
        after.insert(element + 1, {at.x(), at.y(), 0.0});
        return command(QStringLiteral("fake insert"), pts, after, true);
    }
    QUndoCommand *deleteCommand(const QVector<int> &indices) override
    {
        QVector<SectionVertex> after;
        for (int i = 0; i < pts.size(); ++i)
            if (!indices.contains(i))
                after.append(pts[i]);
        return command(QStringLiteral("fake delete"), pts, after, true);
    }
    const sg::SectionValidation &validation() const override { return m_ok; }
    bool fullProperties(SectionFullProperties *) const override { return false; }
    bool propertiesAtDepth(double, sg::SectionDepthProperties *) const override { return false; }

    void set(const QVector<SectionVertex> &to, bool restructure)
    {
        pts = to;
        emit restructure ? pointsRestructured() : pointsChanged();
    }

private:
    QUndoCommand *command(const QString &text, QVector<SectionVertex> before,
                          QVector<SectionVertex> after, bool restructure)
    {
        struct Command : QUndoCommand {
            FakePoints *f;
            QVector<SectionVertex> before, after;
            bool restructure;
            void undo() override { f->set(before, restructure); }
            void redo() override { f->set(after, restructure); }
        };
        auto *c = new Command;
        c->setText(text);
        c->f = this;
        c->before = std::move(before);
        c->after = std::move(after);
        c->restructure = restructure;
        return c;
    }

    sg::SectionValidation m_ok{0};
};

} // namespace

class TestSectionGeometryCanvas : public QObject
{
    Q_OBJECT

private slots:
    // ── Geometry helpers ────────────────────────────────────────────────────

    void elementMidpointAndBulgeThroughPointAgree()
    {
        const auto c = circle4(0.6);
        QVERIFY(closePt(sg::elementMidpoint(c[0], c[1]),
                        QPointF(0.6 * std::sqrt(0.5), 0.6 * std::sqrt(0.5))));
        const SectionVertex a{0.0, 0.0, 0.0}, b{1.0, 0.0, 0.0};
        QVERIFY(closePt(sg::elementMidpoint(a, b), QPointF(0.5, 0.0)));

        for (double bulge : {kQuarterBulge, -0.3, 0.0, 1.0}) {
            SectionVertex s{0.2, 0.1, bulge};
            const SectionVertex e{1.3, 0.7, 0.0};
            QVERIFY2(close(sg::bulgeThroughPoint(s, e, sg::elementMidpoint(s, e)), bulge),
                     qPrintable(QString::number(bulge)));
        }
        // Traveling +x, a positive bulge bows to the right (down).
        QVERIFY(close(sg::bulgeThroughPoint(a, b, {0.5, -0.25}), 0.5));
        QCOMPARE(sg::bulgeThroughPoint(a, b, {0.5, -9.0}), 1.0);
        QCOMPARE(sg::bulgeThroughPoint(a, b, {0.5, 9.0}), -1.0);
        QCOMPARE(sg::bulgeThroughPoint(a, a, {0.5, 9.0}), 0.0);
    }

    void splitElementKeepsTheShape()
    {
        const auto c = circle4(0.6);
        const QPointF near(0.66 * std::cos(kPi / 8), 0.66 * std::sin(kPi / 8)); // off the arc
        QPointF at;
        double b1 = 0, b2 = 0;
        QVERIFY(sg::splitElement(c[0], c[1], near, &at, &b1, &b2));
        QVERIFY(closePt(at, QPointF(0.6 * std::cos(kPi / 8), 0.6 * std::sin(kPi / 8))));
        QVERIFY(close(b1, std::tan(kPi / 32)));
        QVERIFY(close(b2, std::tan(3 * kPi / 32)));

        const SectionVertex a{0.0, 0.0, 0.0}, b{1.0, 0.0, 0.0};
        QVERIFY(sg::splitElement(a, b, {0.25, 0.1}, &at, &b1, &b2));
        QVERIFY(closePt(at, QPointF(0.25, 0.0)));
        QCOMPARE(b1, 0.0);
        QCOMPARE(b2, 0.0);
        QVERIFY(!sg::splitElement(a, b, {-0.5, 0.0}, &at, &b1, &b2)); // beyond the start
        QVERIFY(!sg::splitElement(a, a, {0.0, 0.0}, &at, &b1, &b2));  // no length
    }

    void distanceBoundsAndSampling()
    {
        const auto c = circle4(0.6);
        QVERIFY(close(sg::distanceToElement(c[0], c[1], {0.0, 0.0}), 0.6));
        QVERIFY(sg::distanceToElement(c[0], c[1], sg::elementMidpoint(c[0], c[1])) < 1e-12);
        const SectionVertex a{0.0, 0.0, 0.0}, b{1.0, 0.0, 0.0};
        QVERIFY(close(sg::distanceToElement(a, b, {0.5, 0.3}), 0.3));
        QVERIFY(close(sg::distanceToElement(a, b, {2.0, 0.0}), 1.0));

        const QRectF cb = sg::boundaryBounds(c);
        QVERIFY(closePt(cb.topLeft(), QPointF(-0.6, -0.6)));
        QVERIFY(closePt(cb.bottomRight(), QPointF(0.6, 0.6)));
        auto sq = square();
        sq[0].bulge = 1.0; // the bottom becomes a half circle hanging below
        const QRectF sb = sg::boundaryBounds(sq);
        QVERIFY(close(sb.top(), -0.5)); // y up: top() is the smallest y
        QVERIFY(sg::boundaryBounds({}).isNull());

        const auto arc = sg::sampleElement(c[0], c[1]);
        QVERIFY(arc.size() >= 8);
        QVERIFY(closePt(arc.first(), QPointF(0.6, 0.0)));
        for (const QPointF &p : arc)
            QVERIFY(close(std::hypot(p.x(), p.y()), 0.6));
        QCOMPARE(sg::sampleElement(a, b).size(), 1);
    }

    // ── Snapping ────────────────────────────────────────────────────────────

    void snapsToAnotherVertexBeforeTheGrid()
    {
        const auto v = square();
        SectionSnapOptions o;
        o.grid = false;
        o.tolerance = 0.05;
        auto r = snapVertexPosition({1.03, 0.5}, 2, v, o);
        QCOMPARE(r.point.x(), 1.0);
        QCOMPARE(r.point.y(), 0.5);
        QCOMPARE(r.alignedXWith, 1);
        QCOMPARE(r.alignedYWith, -1);

        o.grid = true;
        o.gridStep = 0.25;
        r = snapVertexPosition({1.02, 0.6}, 2, v, o);
        QCOMPARE(r.point, QPointF(1.0, 0.5));
        QVERIFY(r.alignedXWith >= 0);
        QVERIFY(r.gridY);
        QVERIFY(!r.gridX);

        r = snapVertexPosition({0.66, 0.2}, 2, v, o); // off both diagonals and every vertex
        QCOMPARE(r.point, QPointF(0.75, 0.25));
        QVERIFY(r.gridX && r.gridY);

        // The vertex being moved is not a target: it would stick where it was.
        auto kite = v;
        kite[2] = {1.3, 1.1, 0.0};
        o.grid = false;
        r = snapVertexPosition({1.32, 1.12}, 2, kite, o);
        QCOMPARE(r.point, QPointF(1.32, 1.12));
        QCOMPARE(r.alignedXWith, -1);
        QCOMPARE(r.alignedYWith, -1);
    }

    void snapsToADiagonalFromANeighbor()
    {
        const auto v = square();
        SectionSnapOptions o;
        o.grid = false;
        o.tolerance = 0.05;
        const auto r = snapVertexPosition({1.52, 0.49}, 2, v, o);
        QCOMPARE(r.angleFrom, 1);
        QVERIFY(close(r.point.x() - 1.0, r.point.y())); // on the 45-degree line from (1, 0)
        QVERIFY(close(r.point.x(), 1.505, 1e-9));

        o.angles = false;
        o.vertices = false;
        const auto raw = snapVertexPosition({1.52, 0.49}, 2, v, o);
        QCOMPARE(raw.point, QPointF(1.52, 0.49));
        QCOMPARE(raw.angleFrom, -1);
    }

    void snapsEachAxisToItsOwnGridAndReach()
    {
        // As on a drawing exaggerated ten times up and down: the grid and the capture distance
        // up and down are a tenth of those across.
        const auto v = square();
        SectionSnapOptions o;
        o.angles = false;
        o.gridStep = 0.5;
        o.gridStepY = 0.05;
        o.tolerance = 0.05;
        o.toleranceY = 0.005;
        auto r = snapVertexPosition({1.03, 0.43}, 2, v, o);
        QCOMPARE(r.point.x(), 1.0); // vertex 1's X, within reach across
        QCOMPARE(r.alignedXWith, 1);
        QVERIFY(close(r.point.y(), 0.45)); // the grid up and down
        QVERIFY(r.gridY && !r.gridX);

        o.grid = false;
        r = snapVertexPosition({0.62, 0.98}, 2, v, o); // 0.02 from vertex 3's Y: out of reach
        QCOMPARE(r.point, QPointF(0.62, 0.98));
        QCOMPARE(r.alignedYWith, -1);
        r = snapVertexPosition({0.62, 0.997}, 2, v, o);
        QCOMPARE(r.point.y(), 1.0);
        QCOMPARE(r.alignedYWith, 3);

        // Left at 0, the vertical ones are those across.
        o.grid = true;
        o.gridStepY = 0.0;
        o.toleranceY = 0.0;
        o.gridStep = 0.25;
        r = snapVertexPosition({0.66, 0.2}, 2, v, o);
        QCOMPARE(r.point, QPointF(0.75, 0.25));
        r = snapVertexPosition({0.62, 0.98}, 2, v, o);
        QCOMPARE(r.alignedYWith, 3);
    }

    void snapsToADiagonalWithinItsDrawnReach()
    {
        // The diagonal is a true 1:1 slope, drawn ten times steeper; its capture distance is
        // measured as drawn, square to the line on the screen.
        const auto v = square();
        SectionSnapOptions o;
        o.grid = false;
        o.vertices = false;
        o.tolerance = 0.05;
        // 0.06 off the line up and down: within reach at true scale (0.06 / sqrt 2 = 0.042) ...
        auto r = snapVertexPosition({1.56, 0.5}, 2, v, o);
        QCOMPARE(r.angleFrom, 1);
        // ... but not ten times exaggerated (0.06 / sqrt(1.01) = 0.0597).
        o.toleranceY = 0.005;
        r = snapVertexPosition({1.56, 0.5}, 2, v, o);
        QCOMPARE(r.angleFrom, -1);
        QCOMPARE(r.point, QPointF(1.56, 0.5));
        // 0.03 off: within reach either way, and on the 1:1 line from (1, 0).
        r = snapVertexPosition({1.52, 0.49}, 2, v, o);
        QCOMPARE(r.angleFrom, 1);
        QVERIFY(close(r.point.x() - 1.0, r.point.y()));
    }

    // ── Canvas view ─────────────────────────────────────────────────────────

    void viewIsEqualAspectWithYUp()
    {
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        SectionGeometryCanvas c;
        setUp(c, &p, nullptr);
        QVERIFY(c.focusPolicy() & Qt::ClickFocus);
        QVERIFY(!c.accessibleName().isEmpty());

        const QPointF o = c.mapFromModel({0, 0}), x1 = c.mapFromModel({1, 0}),
                      y1 = c.mapFromModel({0, 1});
        QVERIFY(c.rect().contains(o.toPoint()));
        QVERIFY(c.rect().contains(c.mapFromModel({1, 1}).toPoint()));
        QVERIFY(close(x1.x() - o.x(), o.y() - y1.y())); // same scale on both axes, y up
        QVERIFY(x1.x() > o.x());
        QVERIFY(closePt(c.mapToModel(c.mapFromModel({0.3, 0.7})), QPointF(0.3, 0.7)));

        const double step = c.gridStep();
        QVERIFY(step * c.pixelsPerUnit() >= 24.0);
        const double mant = step / std::pow(10.0, std::floor(std::log10(step)));
        QVERIFY(close(mant, 1.0) || close(mant, 2.0) || close(mant, 5.0));
    }

    void wheelZoomKeepsThePointUnderTheCursor()
    {
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        SectionGeometryCanvas c;
        setUp(c, &p, nullptr);
        const QPointF at(130.0, 170.0);
        const QPointF before = c.mapToModel(at);
        const double ppu = c.pixelsPerUnit();
        QWheelEvent wheel(at, c.mapToGlobal(at), QPoint(), QPoint(0, 120), Qt::NoButton,
                          Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(&c, &wheel);
        QVERIFY(c.pixelsPerUnit() > ppu);
        QVERIFY(closePt(c.mapToModel(at), before, 1e-9));
        doubleClick(&c, at, Qt::MiddleButton);
        QVERIFY(close(c.pixelsPerUnit(), ppu));
    }

    void flatSectionsAreDrawnTallerByAConventionalRatio()
    {
        // 40 across and 1 deep: drawn at 4:1, so ten times taller (V:H 10:1).
        const QVector<SectionVertex> flat{
            {0.0, 0.0, 0.0}, {40.0, 0.0, 0.0}, {40.0, 1.0, 0.0}, {0.0, 1.0, 0.0}};
        SectionGeometryProvider p(QStringLiteral("FLAT"));
        QVERIFY(p.setAllVertices(flat));
        SectionGeometryCanvas c;
        setUp(c, &p, nullptr);
        QCOMPARE(c.verticalExaggeration(), 10.0);
        const QPointF o = c.mapFromModel({0, 0}), x1 = c.mapFromModel({1, 0}),
                      y1 = c.mapFromModel({0, 1});
        QVERIFY(close(o.y() - y1.y(), 10.0 * (x1.x() - o.x())));
        QVERIFY(closePt(c.mapToModel(c.mapFromModel({13.3, 0.7})), QPointF(13.3, 0.7)));
        QVERIFY(c.rect().contains(o.toPoint()));
        QVERIFY(c.rect().contains(c.mapFromModel({40, 1}).toPoint()));
        // Its own grid up and down, finer than the one across, lines still 24 px apart or more.
        QVERIFY(c.gridStepY() < c.gridStep());
        QVERIFY(c.gridStepY() * c.pixelsPerUnit() * 10.0 >= 24.0);
        const double mant = c.gridStepY() / std::pow(10.0, std::floor(std::log10(c.gridStepY())));
        QVERIFY(close(mant, 1.0) || close(mant, 2.0) || close(mant, 5.0));
        // And drawn there: a line one step above the top edge, none half a step further, seen
        // between two lines across.
        {
            const double gx = c.gridStep(), gy = c.gridStepY();
            QVERIFY(std::fmod(1.0 + gy, gx) != 0.0);
            const QImage img = c.grab().toImage();
            const qreal dpr = img.devicePixelRatio();
            const QColor base = c.palette().color(QPalette::Base);
            const auto inked = [&](double y) {
                const QPointF at = c.mapFromModel({20.0 + 0.5 * gx, y}) * dpr;
                for (int dy = -1; dy <= 1; ++dy)
                    if (img.pixelColor(int(at.x()), int(at.y()) + dy) != base)
                        return true;
                return false;
            };
            QVERIFY(inked(1.0 + gy));
            QVERIFY(!inked(1.0 + 1.5 * gy));
        }
        // The wheel zoom keeps the point under the cursor up and down too.
        const QPointF at(130.0, 170.0);
        const QPointF before = c.mapToModel(at);
        QWheelEvent wheel(at, c.mapToGlobal(at), QPoint(), QPoint(0, 120), Qt::NoButton,
                          Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(&c, &wheel);
        QVERIFY(closePt(c.mapToModel(at), before, 1e-9));
        QCOMPARE(c.verticalExaggeration(), 10.0);
        // So does a middle-button drag, for the point it grabbed.
        const QPointF grab(200.0, 200.0), to(225.0, 230.0);
        const QPointF held = c.mapToModel(grab);
        mouse(&c, QEvent::MouseButtonPress, grab, Qt::MiddleButton, Qt::MiddleButton);
        mouse(&c, QEvent::MouseMove, to, Qt::NoButton, Qt::MiddleButton);
        mouse(&c, QEvent::MouseButtonRelease, to, Qt::MiddleButton, Qt::NoButton);
        QVERIFY(closePt(c.mapToModel(to), held, 1e-9));

        // Held while the section changes, so nothing moves under the pointer; chosen again when
        // the view is fitted: 40 x 4 is 10:1, drawn 2.5 times taller.
        QVERIFY(p.setVertexAt(2, 40.0, 4.0) && p.setVertexAt(3, 0.0, 4.0));
        QCOMPARE(c.verticalExaggeration(), 10.0);
        c.zoomToExtents();
        QCOMPARE(c.verticalExaggeration(), 2.5);

        // Never flattened, and true to shape where the section is not flat: 5:1 rounds down to 1.
        QVERIFY(p.setAllVertices({{0, 0, 0}, {5, 0, 0}, {5, 1, 0}, {0, 1, 0}}));
        c.zoomToExtents();
        QCOMPARE(c.verticalExaggeration(), 1.0);
        QVERIFY(p.setAllVertices({{0, 0, 0}, {1, 0, 0}, {1, 40, 0}, {0, 40, 0}}));
        c.zoomToExtents();
        QCOMPARE(c.verticalExaggeration(), 1.0);
        QCOMPARE(c.gridStepY(), c.gridStep());

        // A wide, short pane fits the height as drawn, not the true one.
        QVERIFY(p.setAllVertices(flat));
        c.resize(800, 160);
        c.zoomToExtents();
        QCOMPARE(c.verticalExaggeration(), 10.0);
        QVERIFY(c.rect().contains(c.mapFromModel({0, 0}).toPoint()));
        QVERIFY(c.rect().contains(c.mapFromModel({40, 1}).toPoint()));
    }

    void exaggeratedDrawingsSnapNudgeAndPickAsDrawn()
    {
        const QVector<SectionVertex> flat{
            {0.0, 0.0, 0.0}, {40.0, 0.0, 0.0}, {40.0, 1.0, 0.0}, {0.0, 1.0, 0.0}};
        SectionGeometryProvider p(QStringLiteral("FLAT"));
        QVERIFY(p.setAllVertices(flat));
        QUndoStack stack;
        SectionGeometryCanvas c;
        setUp(c, &p, &stack, true);
        c.setSnapToVertices(false);
        c.setSnapToAngles(false);
        QCOMPARE(c.verticalExaggeration(), 10.0);
        const double gx = c.gridStep(), gy = c.gridStepY();

        // A vertex dragged up lands on the grid drawn up and down, not on the one across.
        dragTo(&c, c.mapFromModel({40.0, 1.0}), c.mapFromModel({40.0, 1.37}));
        QVERIFY2(close(p.vertexAt(2).y, std::round(1.37 / gy) * gy),
                 qPrintable(QString::number(p.vertexAt(2).y)));
        QVERIFY(std::round(1.37 / gy) * gy != std::round(1.37 / gx) * gx);
        stack.undo();
        QVERIFY(p.params().vertices == flat);

        // The arrow keys move by the grid of their own axis.
        c.setSelectedVertices({2});
        QTest::keyClick(&c, Qt::Key_Up);
        QVERIFY(close(p.vertexAt(2).y, 1.0 + gy));
        QTest::keyClick(&c, Qt::Key_Right);
        QVERIFY(close(p.vertexAt(2).x, 40.0 + gx));
        stack.undo();
        stack.undo();
        c.setSelectedVertices({});

        // It lines up with another vertex only within reach as drawn: 30 px below vertex 3's
        // level is out of reach up and down, 4 px is in.
        c.setSnapToGrid(false);
        c.setSnapToVertices(true);
        const double ppuY = c.pixelsPerUnit() * c.verticalExaggeration();
        dragTo(&c, c.mapFromModel({40.0, 1.0}), c.mapFromModel({30.0, 1.0}) + QPointF(0.0, 30.0));
        QVERIFY(close(p.vertexAt(2).y, 1.0 - 30.0 / ppuY, 1e-6));
        stack.undo();
        dragTo(&c, c.mapFromModel({40.0, 1.0}), c.mapFromModel({30.0, 1.0}) + QPointF(0.0, 4.0));
        QCOMPARE(p.vertexAt(2).y, 1.0);
        stack.undo();
        c.setSnapToVertices(false);

        // A double-click picks the element within reach on the screen: 20 px above the bed is
        // nothing, 4 px above it is the bed.
        const QPointF bed = c.mapFromModel({20.0, 0.0});
        doubleClick(&c, bed - QPointF(0.0, 20.0));
        QCOMPARE(p.vertexCount(), 4);
        doubleClick(&c, bed - QPointF(0.0, 4.0));
        QCOMPARE(p.vertexCount(), 5);
        QVERIFY(close(p.vertexAt(1).x, 20.0, 1e-6));
    }

    // ── Vertex drags ────────────────────────────────────────────────────────

    void draggingAVertexIsOneUndoStep()
    {
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        QUndoStack stack;
        SectionGeometryCanvas c;
        setUp(c, &p, &stack);
        dragTo(&c, c.mapFromModel({1, 1}), c.mapFromModel({1.3, 1.2}));
        QVERIFY(closePt(QPointF(p.vertexAt(2).x, p.vertexAt(2).y), QPointF(1.3, 1.2)));
        QCOMPARE(stack.count(), 1);
        stack.undo();
        QCOMPARE(p.vertexAt(2).x, 1.0);
        QCOMPARE(p.vertexAt(2).y, 1.0);
        stack.redo();
        QVERIFY(close(p.vertexAt(2).x, 1.3));
    }

    void shiftAndCtrlLockAnAxis()
    {
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        QUndoStack stack;
        SectionGeometryCanvas c;
        setUp(c, &p, &stack);
        dragTo(&c, c.mapFromModel({1, 1}), c.mapFromModel({1.3, 1.2}), Qt::ShiftModifier);
        QCOMPARE(p.vertexAt(2).x, 1.0); // Shift: Y only
        QVERIFY(close(p.vertexAt(2).y, 1.2));
        dragTo(&c, c.mapFromModel({1, 1.2}), c.mapFromModel({1.4, 1.5}), Qt::ControlModifier);
        QVERIFY(close(p.vertexAt(2).x, 1.4)); // Ctrl: X only
        QVERIFY(close(p.vertexAt(2).y, 1.2));
        QCOMPARE(stack.count(), 2);
    }

    void escapeCancelsADrag()
    {
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        QUndoStack stack;
        SectionGeometryCanvas c;
        setUp(c, &p, &stack);
        const QPointF from = c.mapFromModel({1, 1}), to = c.mapFromModel({1.3, 1.3});
        mouse(&c, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
        mouse(&c, QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
        QVERIFY(close(p.vertexAt(2).x, 1.3));
        QTest::keyClick(&c, Qt::Key_Escape);
        mouse(&c, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
        QCOMPARE(p.vertexAt(2).x, 1.0);
        QCOMPARE(p.vertexAt(2).y, 1.0);
        QCOMPARE(stack.count(), 0);
    }

    void dragSnapsUnlessAltIsHeld()
    {
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        QUndoStack stack;
        SectionGeometryCanvas c;
        setUp(c, &p, &stack);
        c.setSnapToVertices(true);
        const double tol = 8.0 / c.pixelsPerUnit();
        const double y = 0.75 * tol; // inside the capture distance of y = 0, past the drag start

        dragTo(&c, c.mapFromModel({1, 1}), c.mapFromModel({1.6, y}));
        QCOMPARE(p.vertexAt(2).y, 0.0); // took vertices 0 and 1's Y
        QVERIFY(close(p.vertexAt(2).x, 1.6));

        dragTo(&c, c.mapFromModel({1.6, 0.0}), c.mapFromModel({1.6, y}), Qt::AltModifier);
        QVERIFY(close(p.vertexAt(2).y, y));
    }

    // ── Arc handles ─────────────────────────────────────────────────────────

    void draggingAnArcHandleSetsTheBulge()
    {
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        QUndoStack stack;
        SectionGeometryCanvas c;
        setUp(c, &p, &stack);
        dragTo(&c, c.mapFromModel({0.5, 0.0}), c.mapFromModel({0.5, -0.25}));
        QVERIFY(close(p.vertexAt(0).bulge, 0.5));
        QCOMPARE(stack.count(), 1);
        stack.undo();
        QCOMPARE(p.vertexAt(0).bulge, 0.0);
        stack.redo();

        // Double-click the handle, now on the arc, to straighten the element.
        doubleClick(&c, c.mapFromModel(sg::elementMidpoint(p.vertexAt(0), p.vertexAt(1))));
        QCOMPARE(p.vertexAt(0).bulge, 0.0);
        QCOMPARE(stack.count(), 2);
        QCOMPARE(p.vertexCount(), 4);
    }

    // ── Insert ──────────────────────────────────────────────────────────────

    void doubleClickingAStraightElementInsertsAVertex()
    {
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        QUndoStack stack;
        SectionGeometryCanvas c;
        setUp(c, &p, &stack);
        QSignalSpy selection(&c, &SectionGeometryCanvas::selectionChanged);
        doubleClick(&c, c.mapFromModel({0.25, 0.0}));
        QCOMPARE(p.vertexCount(), 5);
        QVERIFY(closePt(QPointF(p.vertexAt(1).x, p.vertexAt(1).y), QPointF(0.25, 0.0)));
        QCOMPARE(stack.count(), 1);
        QCOMPARE(c.selectedVertices(), QVector<int>{1});
        QVERIFY(selection.count() >= 1);
        stack.undo();
        QCOMPARE(p.vertexCount(), 4);
    }

    void insertingOnAnArcKeepsTheSection()
    {
        SectionGeometryProvider p(QStringLiteral("CIRC"));
        QVERIFY(p.setAllVertices(circle4(0.6)));
        const auto original = p.params();
        SectionFullProperties before;
        QVERIFY(p.fullProperties(&before));
        QUndoStack stack;
        SectionGeometryCanvas c;
        setUp(c, &p, &stack);

        doubleClick(&c, c.mapFromModel({0.6 * std::cos(kPi / 8), 0.6 * std::sin(kPi / 8)}));
        QCOMPARE(p.vertexCount(), 5);
        QVERIFY(close(std::hypot(p.vertexAt(1).x, p.vertexAt(1).y), 0.6));
        QVERIFY(close(p.vertexAt(0).bulge, std::tan(kPi / 32), 1e-6));
        QVERIFY(close(p.vertexAt(1).bulge, std::tan(3 * kPi / 32), 1e-6));
        SectionFullProperties after;
        QVERIFY(p.fullProperties(&after));
        QVERIFY(close(after.area, before.area, 1e-9));
        QVERIFY(close(after.depth, before.depth, 1e-9));
        QCOMPARE(stack.count(), 1);
        stack.undo();
        QVERIFY(p.params() == original);
    }

    // ── Selection and keys ──────────────────────────────────────────────────

    void clicksSelectAndDeleteRemovesTheSelection()
    {
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        QUndoStack stack;
        SectionGeometryCanvas c;
        setUp(c, &p, &stack);
        QSignalSpy changed(&c, &SectionGeometryCanvas::selectionChanged);

        click(&c, c.mapFromModel({1, 0}));
        QCOMPARE(c.selectedVertices(), QVector<int>{1});
        click(&c, c.mapFromModel({0, 1}), Qt::ControlModifier);
        QCOMPARE(c.selectedVertices(), (QVector<int>{1, 3}));
        click(&c, c.mapFromModel({1, 0}), Qt::ControlModifier);
        QCOMPARE(c.selectedVertices(), QVector<int>{3});
        click(&c, c.mapFromModel({0.5, 0.5}));
        QVERIFY(c.selectedVertices().isEmpty());
        QCOMPARE(changed.count(), 4);
        QCOMPARE(stack.count(), 0); // clicks move nothing

        c.setSelectedVertices({1, 3, 99});
        QCOMPARE(c.selectedVertices(), (QVector<int>{1, 3}));
        QTest::keyClick(&c, Qt::Key_Delete);
        QCOMPARE(p.vertexCount(), 2);
        QCOMPARE(stack.count(), 1);
        QVERIFY(c.selectedVertices().isEmpty());
        stack.undo();
        QCOMPARE(p.vertexCount(), 4);
    }

    void sharesItsSelectionWithATable()
    {
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        QUndoStack stack;
        SectionGeometryCanvas c;
        setUp(c, &p, &stack);
        // A vertex table: row i is vertex i.
        QStandardItemModel rows(4, 5);
        QItemSelectionModel selection(&rows);
        c.setSelectionModel(&selection);
        QSignalSpy changed(&c, &SectionGeometryCanvas::selectionChanged);
        const auto selectedRows = [&selection] {
            QVector<int> r;
            for (const QModelIndex &i : selection.selectedRows())
                r << i.row();
            std::sort(r.begin(), r.end());
            return r;
        };

        // Rows picked in the table are the selected vertices; one cell picks its vertex.
        selection.select(QItemSelection(rows.index(1, 0), rows.index(1, 4)),
                         QItemSelectionModel::ClearAndSelect);
        QCOMPARE(c.selectedVertices(), QVector<int>{1});
        QCOMPARE(changed.count(), 1);
        selection.select(rows.index(3, 2), QItemSelectionModel::Select);
        QCOMPARE(c.selectedVertices(), (QVector<int>{1, 3}));

        // A vertex picked in the drawing selects its whole row and becomes the current row.
        click(&c, c.mapFromModel({1, 1}));
        QCOMPARE(c.selectedVertices(), QVector<int>{2});
        QCOMPARE(selectedRows(), QVector<int>{2});
        QCOMPARE(selection.currentIndex().row(), 2);
        click(&c, c.mapFromModel({0, 0}), Qt::ControlModifier);
        QCOMPARE(selectedRows(), (QVector<int>{0, 2}));
        QCOMPARE(selection.currentIndex().row(), 0);
        c.setSelectedVertices({3, 99});
        QCOMPARE(selectedRows(), QVector<int>{3});
        QCOMPARE(selection.currentIndex().row(), 3);
        click(&c, c.mapFromModel({0.5, 0.5}));
        QVERIFY(selection.selection().isEmpty());
        QVERIFY(c.selectedVertices().isEmpty());

        // Deleting from the drawing clears both; a reset of the table clears the drawing's.
        c.setSelectedVertices({1});
        QTest::keyClick(&c, Qt::Key_Delete);
        QCOMPARE(p.vertexCount(), 3);
        QVERIFY(selection.selection().isEmpty());
        stack.undo();
        selection.select(rows.index(2, 0), QItemSelectionModel::Select);
        QCOMPARE(c.selectedVertices(), QVector<int>{2});
        rows.clear();
        QVERIFY(c.selectedVertices().isEmpty());

        // Without a selection model the drawing keeps its own again, and the table's no longer
        // reaches it.
        c.setSelectionModel(nullptr);
        c.setSelectedVertices({1});
        QCOMPARE(c.selectedVertices(), QVector<int>{1});
        rows.setRowCount(4);
        rows.setColumnCount(5);
        selection.select(rows.index(2, 0), QItemSelectionModel::Select);
        QCOMPARE(c.selectedVertices(), QVector<int>{1});
    }

    void arrowKeysMoveTheSelectionByOneGridStep()
    {
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        QUndoStack stack;
        SectionGeometryCanvas c;
        setUp(c, &p, &stack);
        const double step = c.gridStep();
        c.setSelectedVertices({0, 1});
        QTest::keyClick(&c, Qt::Key_Right);
        QVERIFY(close(p.vertexAt(0).x, step));
        QVERIFY(close(p.vertexAt(1).x, 1.0 + step));
        QTest::keyClick(&c, Qt::Key_Up);
        QVERIFY(close(p.vertexAt(0).y, step));
        QCOMPARE(stack.count(), 2);
        stack.undo();
        stack.undo();
        QVERIFY(p.params().vertices == square());
    }

    void editsGoStraightToTheProviderWithoutAStack()
    {
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        SectionGeometryCanvas c;
        setUp(c, &p, nullptr);
        dragTo(&c, c.mapFromModel({1, 1}), c.mapFromModel({1.3, 1.2}));
        QVERIFY(close(p.vertexAt(2).x, 1.3));
        doubleClick(&c, c.mapFromModel({0.25, 0.0}));
        QCOMPARE(p.vertexCount(), 5);
    }

    // ── Water ───────────────────────────────────────────────────────────────

    void waterLevelFollowsDepthAndScale()
    {
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        QVERIFY(p.setSectionFlags(2.0, false));
        SectionGeometryCanvas c;
        setUp(c, &p, nullptr);
        QVERIFY(std::isnan(c.waterLevel())); // none until a depth is given
        c.setWaterDepth(1.0);
        QVERIFY(close(c.waterLevel(), 0.5)); // the lowest point + depth / scale

        SectionGeometryProvider circ(QStringLiteral("CIRC"));
        QVERIFY(circ.setAllVertices(circle4(0.6)));
        c.setProvider(&circ);
        c.setWaterDepth(0.6);
        QVERIFY(close(c.waterLevel(), 0.0));
        c.setWaterDepth(-1.0);
        QVERIFY(std::isnan(c.waterLevel()));

        c.setWaterDepth(0.6);
        QVERIFY(circ.setAllVertices(bowTie()));
        QVERIFY(std::isnan(c.waterLevel())); // no section, no water
    }

    void renderedCanvasShowsWaterAndSection()
    {
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        SectionGeometryCanvas c;
        setUp(c, &p, nullptr);
        c.setWaterDepth(0.5);
        const QImage img = c.grab().toImage();
        const qreal dpr = img.devicePixelRatio();
        const auto pixel = [&](double x, double y) {
            const QPointF px = c.mapFromModel({x, y}) * dpr;
            return img.pixelColor(px.toPoint());
        };
        using openswmmvis::sectionview::DiagramRole;
        using openswmmvis::sectionview::diagramFillColor;
        // Compared as 8-bit RGB: the painted pixel is 8-bit, the role color is not.
        QCOMPARE(pixel(0.53, 0.27).rgb(), diagramFillColor(DiagramRole::Water, c.palette()).rgb());
        QCOMPARE(pixel(0.53, 0.73).rgb(),
                 diagramFillColor(DiagramRole::Conduit, c.palette()).rgb());

        const QString dir = outDir();
        if (dir.isEmpty())
            return;
        QDir().mkpath(dir);
        QVERIFY(img.save(QDir(dir).filePath(QStringLiteral("square_half_full.png"))));

        SectionGeometryProvider circ(QStringLiteral("CIRC"));
        QVERIFY(circ.setAllVertices(circle4(0.6)));
        c.setProvider(&circ);
        c.setWaterDepth(0.9);
        c.setSelectedVertices({1});
        QVERIFY(c.grab().save(QDir(dir).filePath(QStringLiteral("circle_four_arcs.png"))));

        SectionGeometryProvider chan(QStringLiteral("CHAN"));
        QVERIFY(chan.setAllVertices(channel()));
        QVERIFY(chan.setSectionFlags(1.0, true));
        c.setProvider(&chan);
        c.setWaterDepth(3.0);
        QVERIFY(c.grab().save(QDir(dir).filePath(QStringLiteral("open_channel.png"))));

        SectionGeometryProvider bad(QStringLiteral("BAD"));
        QVERIFY(bad.setAllVertices(bowTie()));
        c.setProvider(&bad);
        QVERIFY(c.grab().save(QDir(dir).filePath(QStringLiteral("crossing_boundary.png"))));
    }

    // ── Section View dimensions (the painter the canvas shares) ─────────────

    void sectionDiagramDrawsItsDimensions()
    {
        using namespace openswmmvis::sectionview;
        SectionDiagramModel model;
        DiagramPoly box;
        box.pts << QPointF(0, 0) << QPointF(2, 0) << QPointF(2, 1) << QPointF(0, 1);
        model.polys << box;
        DiagramDim width;
        width.from = {0, 0};
        width.to = {2, 0};
        width.text = QStringLiteral("2 m");
        DiagramDim height;
        height.from = {0, 1};
        height.to = {0, 0};
        height.text = QStringLiteral("1 m");
        height.accent = true;
        model.dims << width << height;

        QPalette pal;
        QImage img(480, 360, QImage::Format_ARGB32_Premultiplied);
        img.fill(pal.color(QPalette::Base));
        {
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing);
            paintSectionDiagram(p, QRectF(img.rect()), model, pal);
        }
        // The dimension ink (and the accent for the accented one) is on the image; antialiased
        // lines rarely hit a color exactly, so count pixels within a few levels of it.
        const QColor ink = pal.color(QPalette::Accent).darker(115);
        const QColor accent = pal.color(QPalette::Accent);
        const auto near = [](QRgb c, const QColor &want) {
            return std::abs(qRed(c) - want.red()) <= 24 &&
                   std::abs(qGreen(c) - want.green()) <= 24 &&
                   std::abs(qBlue(c) - want.blue()) <= 24;
        };
        int inkPixels = 0, accentPixels = 0;
        for (int y = 0; y < img.height(); ++y)
            for (int x = 0; x < img.width(); ++x) {
                const QRgb c = img.pixel(x, y);
                inkPixels += near(c, ink);
                accentPixels += near(c, accent);
            }
        if (const QString dir = outDir(); !dir.isEmpty()) {
            QDir().mkpath(dir);
            QVERIFY(img.save(QDir(dir).filePath(QStringLiteral("section_diagram_dimensions.png"))));
        }
        QVERIFY(inkPixels > 20);
        QVERIFY(accentPixels > 20);
    }

    // ── Depth scrubber ──────────────────────────────────────────────────────

    void scrubberReadsTheEngineAtTheChosenDepth()
    {
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        SectionDepthScrubber s;
        s.setUnitsSuffix(QStringLiteral("m"));
        QSignalSpy depth(&s, &SectionDepthScrubber::depthChanged);
        s.setProvider(&p);
        auto *slider = s.findChild<QSlider *>(QStringLiteral("sectionDepthSlider"));
        auto *spin = s.findChild<QDoubleSpinBox *>(QStringLiteral("sectionDepthSpin"));
        auto *readout = s.findChild<QLabel *>(QStringLiteral("sectionDepthReadout"));
        QVERIFY(slider && spin && readout);
        QVERIFY(!slider->accessibleName().isEmpty());
        QVERIFY(!spin->accessibleName().isEmpty());

        QVERIFY(s.isEnabled());
        QVERIFY(close(spin->maximum(), 1.0, 1e-6));
        QVERIFY(close(s.depth(), 0.5, 1e-6)); // half full to start
        QCOMPARE(depth.count(), 1);

        sg::SectionDepthProperties at;
        QVERIFY(p.propertiesAtDepth(s.depth(), &at));
        QVERIFY(s.readoutText().contains(QString::number(at.area, 'g', 6)));
        QVERIFY(s.readoutText().contains(QString::number(at.hydraulicRadius, 'g', 6)));
        QVERIFY(s.readoutText().contains(QStringLiteral("m²")));
        QCOMPARE(readout->text(), s.readoutText());

        s.setDepth(0.25);
        QCOMPARE(depth.count(), 2);
        QCOMPARE(depth.last().at(0).toDouble(), 0.25);
        QCOMPARE(slider->value(), 250);
        QCOMPARE(spin->value(), 0.25);
        s.setDepth(0.25); // the same depth: silent
        QCOMPARE(depth.count(), 2);
        s.setDepth(5.0);
        QVERIFY(close(s.depth(), 1.0, 1e-6)); // clamped to full

        spin->setValue(0.75);
        QVERIFY(close(s.depth(), 0.75, 1e-9));
        QCOMPARE(slider->value(), 750);
        slider->setValue(100);
        QVERIFY(close(s.depth(), 0.1, 1e-9));
        QVERIFY(close(spin->value(), 0.1, 1e-6));
    }

    void scrubberFollowsTheSection()
    {
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        SectionDepthScrubber s;
        s.setProvider(&p);
        auto *spin = s.findChild<QDoubleSpinBox *>(QStringLiteral("sectionDepthSpin"));

        QVERIFY(p.setSectionFlags(2.0, false));
        QVERIFY(close(spin->maximum(), 2.0, 1e-6));
        QVERIFY(close(s.depth(), 0.5, 1e-6)); // kept while it fits

        QVERIFY(p.setAllVertices(bowTie()));
        QVERIFY(!s.isEnabled());
        QVERIFY(s.readoutText().contains(p.validation().message));

        QVERIFY(p.setAllVertices(square(0.4)));
        QVERIFY(s.isEnabled());
        QVERIFY(s.depth() <= 0.8 + 1e-9); // clamped to the new full depth (0.4 * scale 2)
    }

    // ── Phase 4: dimensions ─────────────────────────────────────────────────

    void dimensionsGiveHeightWidthAndBed()
    {
        using openswmmvis::sectionview::sectionDimensions;
        // A square: height and width; its bed is the whole width, so no bed dimension.
        auto dims = sectionDimensions(square(), false, 2.0, QStringLiteral("m"));
        QCOMPARE(dims.size(), 2);
        QCOMPARE(dims[0].from, QPointF(0, 1)); // height, drawn on the left, top to bottom
        QCOMPARE(dims[0].to, QPointF(0, 0));
        QCOMPARE(dims[0].text, QStringLiteral("2 m"));
        QCOMPARE(dims[1].from, QPointF(0, 1)); // width, along the top
        QCOMPARE(dims[1].to, QPointF(1, 1));
        QCOMPARE(dims[1].text, QStringLiteral("2 m"));
        QVERIFY(dims[1].pixelOffset < 0.0); // above the section (screen y is down)
        QVERIFY(dims[0].pixelOffset > 0.0); // left of it

        // An open trapezoid: the bed is narrower than the top, so it is dimensioned below.
        const QVector<SectionVertex> trap{{-2, 2, 0}, {-1, 0, 0}, {1, 0, 0}, {2, 2, 0}};
        dims = sectionDimensions(trap, true, 1.0, QString());
        QCOMPARE(dims.size(), 3);
        QCOMPARE(dims[2].from, QPointF(-1, 0));
        QCOMPARE(dims[2].to, QPointF(1, 0));
        QCOMPARE(dims[2].text, QStringLiteral("2"));
        QVERIFY(dims[2].pixelOffset > 0.0); // below
        QCOMPARE(dims[1].text, QStringLiteral("4"));

        // Arcs count in the extents; four significant digits.
        dims = sectionDimensions(circle4(0.6), false, 1.0, QStringLiteral("m"));
        QCOMPARE(dims.size(), 2);
        QCOMPARE(dims[0].text, QStringLiteral("1.2 m"));
        dims = sectionDimensions(channel(), true, 0.123456, QStringLiteral("ft"));
        QCOMPARE(dims[0].text, QStringLiteral("0.5926 ft"));

        QVERIFY(sectionDimensions({}, false, 1.0, QString()).isEmpty());
    }

    void canvasDrawsItsDimensions()
    {
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        SectionGeometryCanvas c;
        setUp(c, &p, nullptr);
        c.setUnitsSuffix(QStringLiteral("m"));
        const QImage img = c.grab().toImage();
        const QColor ink = c.palette().color(QPalette::Accent).darker(115);
        // The width dimension (line, arrowheads, text) is in the band above the top edge, the
        // height one in the band left of the left edge; nothing of it sits below the bottom.
        const QPointF topMid = c.mapFromModel({0.5, 1.0});
        const QPointF leftMid = c.mapFromModel({0.0, 0.5});
        const QPointF bottomMid = c.mapFromModel({0.5, 0.0});
        QVERIFY(countNear(img, QRectF(topMid - QPointF(60, 44), QSizeF(120, 40)), ink) > 10);
        QVERIFY(countNear(img, QRectF(leftMid - QPointF(44, 60), QSizeF(40, 120)), ink) > 10);
        QCOMPARE(countNear(img, QRectF(bottomMid + QPointF(-60, 6), QSizeF(120, 30)), ink), 0);
        if (const QString dir = outDir(); !dir.isEmpty()) {
            QDir().mkpath(dir);
            QVERIFY(img.save(QDir(dir).filePath(QStringLiteral("square_dimensions.png"))));
        }
    }

    // ── Phase 4: validation display ─────────────────────────────────────────

    void crossingSegmentsAreDrawnInTheErrorColor()
    {
        SectionGeometryProvider p(QStringLiteral("BAD"));
        QVERIFY(p.setAllVertices(bowTie()));
        QCOMPARE(p.validation().codeName, QStringLiteral("SELF_INTERSECTING"));
        const int a = p.validation().element, b = p.validation().partner;
        QVERIFY((a == 0 && b == 2) || (a == 2 && b == 0));
        SectionGeometryCanvas c;
        setUp(c, &p, nullptr);
        const QImage img = c.grab().toImage();
        const QColor error = openswmmvis::ui::ThemeManager::instance()->colors().error;
        const QColor ink = c.palette().color(QPalette::WindowText);
        QVERIFY(colorNear(img, c.mapFromModel({0.25, 0.25}), error));    // segment 0
        QVERIFY(colorNear(img, c.mapFromModel({0.75, 0.25}), error));    // segment 2
        QVERIFY(colorNear(img, c.mapFromModel({1.0, 0.3}), ink, 1, 80)); // segment 1 is fine
        QVERIFY(!colorNear(img, c.mapFromModel({1.0, 0.3}), error));
        if (const QString dir = outDir(); !dir.isEmpty()) {
            QDir().mkpath(dir);
            QVERIFY(img.save(QDir(dir).filePath(QStringLiteral("crossing_segments_red.png"))));
        }
    }

    void aRefusalWithoutASegmentColorsTheWholeOutline()
    {
        SectionGeometryProvider p(QStringLiteral("TWO"));
        QVERIFY(p.setAllVertices({{0, 0, 0}, {1, 0, 0}}));
        QCOMPARE(p.validation().codeName, QStringLiteral("TOO_FEW_POINTS"));
        SectionGeometryCanvas c;
        setUp(c, &p, nullptr);
        const QColor error = openswmmvis::ui::ThemeManager::instance()->colors().error;
        QVERIFY(colorNear(c.grab().toImage(), c.mapFromModel({0.25, 0.0}), error));

        QVERIFY(p.setAllVertices(square())); // valid again: the ordinary ink
        const QImage ok = c.grab().toImage();
        QVERIFY(!colorNear(ok, c.mapFromModel({0.25, 0.0}), error));
        QVERIFY(colorNear(ok, c.mapFromModel({0.25, 0.0}), c.palette().color(QPalette::WindowText),
                          1, 80));
    }

    // ── Phase 4: perimeter and velocity in the readout ──────────────────────

    void readoutAddsPerimeterAndVelocity()
    {
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        SectionDepthScrubber s;
        s.setUnitsSuffix(QStringLiteral("m"));
        s.setProvider(&p);
        auto *flow = s.findChild<QDoubleSpinBox *>(QStringLiteral("sectionFlowSpin"));
        QVERIFY(flow);
        QVERIFY(!flow->accessibleName().isEmpty());
        QCOMPARE(flow->suffix(), QStringLiteral(" m³/s"));

        sg::SectionDepthProperties at;
        QVERIFY(p.propertiesAtDepth(s.depth(), &at));
        const QString perimeter = QString::number(at.area / at.hydraulicRadius, 'g', 6);
        QVERIFY2(s.readoutText().contains(QStringLiteral("Wetted perimeter ") + perimeter +
                                          QStringLiteral(" m")),
                 qPrintable(s.readoutText()));
        QVERIFY(!s.readoutText().contains(QStringLiteral("Velocity"))); // no flow typed yet

        flow->setValue(0.25);
        const QString velocity = QString::number(0.25 / at.area, 'g', 6);
        QVERIFY2(s.readoutText().contains(QStringLiteral("Velocity ") + velocity +
                                          QStringLiteral(" m/s")),
                 qPrintable(s.readoutText()));
        s.setDepth(0.25); // the velocity follows the depth
        QVERIFY(p.propertiesAtDepth(0.25, &at));
        QVERIFY(s.readoutText().contains(QString::number(0.25 / at.area, 'g', 6)));
    }

    // ── A parametric shape (Phase 5d-1) ─────────────────────────────────────

    void parametricShapeShowsTheEngineOutline()
    {
        using openswmmvis::sectionview::DiagramDim;
        using openswmmvis::sectionview::DiagramRole;
        using openswmmvis::sectionview::diagramFillColor;
        using openswmmvis::sectionview::ParametricSection;
        using openswmmvis::sectionview::outlineBoundary;
        using openswmmvis::sectionview::sectionDimensions;
        const auto close = [](double a, double b) { return std::abs(a - b) <= 1e-9; };

        // An open trapezoid 1 m deep, its bed 2 m wide and its sides 1 : 1, so 4 m wide at the top.
        ParametricSection s;
        s.setGeometry(SWMM_XSECT_TRAPEZOIDAL, 1.0, 2.0, 1.0, 1.0, true);
        QVERIFY(s.validation().ok());
        QVERIFY(s.isOpen());
        const QVector<sg::SectionVertex> vs = outlineBoundary(s.outline());
        QCOMPARE(vs.size(), s.outline().size());
        // The closing element is the free top, from the right bank back to the left.
        QVERIFY(close(vs.first().y, 1.0) && close(vs.last().y, 1.0));
        QVERIFY(vs.first().x < 0.0 && vs.last().x > 0.0);
        // So the dimensions give the depth, the top width and the bed.
        QStringList texts;
        for (const DiagramDim &d : sectionDimensions(vs, true, 1.0, QStringLiteral("m")))
            texts << d.text;
        QCOMPARE(texts, QStringList(
                            {QStringLiteral("1 m"), QStringLiteral("4 m"), QStringLiteral("2 m")}));

        SectionGeometryCanvas c;
        c.resize(400, 400);
        c.setParametricSection(&s);
        c.show();
        c.zoomToExtents();
        QCOMPARE(c.parametricSection(), &s);
        QVERIFY(!c.provider());
        const QRectF b = s.outline().boundingRect();
        // Fitted inside the margins the dimension lines need.
        const QRectF inside = QRectF(c.rect()).adjusted(40.0, 40.0, -40.0, -40.0);
        for (const QPointF &corner : {b.topLeft(), b.bottomRight()})
            QVERIFY(inside.contains(c.mapFromModel(corner)));
        // The water fills from the invert.
        c.setWaterDepth(0.5);
        QVERIFY(close(c.waterLevel(), 0.5));
        const QImage img = c.grab().toImage();
        const qreal dpr = img.devicePixelRatio();
        const auto pixel = [&](double x, double y) {
            return img.pixelColor((c.mapFromModel({x, y}) * dpr).toPoint());
        };
        QCOMPARE(pixel(0.53, 0.27).rgb(), diagramFillColor(DiagramRole::Water, c.palette()).rgb());
        QCOMPARE(pixel(0.53, 0.73).rgb(),
                 diagramFillColor(DiagramRole::Conduit, c.palette()).rgb());
        const QString dir = outDir();
        if (!dir.isEmpty()) {
            QDir().mkpath(dir);
            QVERIFY(img.save(QDir(dir).filePath(QStringLiteral("parametric_trapezoid.png"))));
            ParametricSection circle;
            circle.setGeometry(SWMM_XSECT_CIRCULAR, 1.0, 0.0, 0.0, 0.0, true);
            c.setParametricSection(&circle);
            c.setWaterDepth(0.6);
            QVERIFY(c.grab().save(QDir(dir).filePath(QStringLiteral("parametric_circle.png"))));
            c.setParametricSection(&s);
        }

        // Values the engine refuses: no water, and the engine's message.
        s.setGeometry(SWMM_XSECT_TRAPEZOIDAL, 0.0, 2.0, 1.0, 1.0, true);
        QVERIFY(!s.validation().ok());
        QVERIFY(s.outline().isEmpty());
        QVERIFY(std::isnan(c.waterLevel()));
        if (!dir.isEmpty())
            QVERIFY(c.grab().save(QDir(dir).filePath(QStringLiteral("parametric_refused.png"))));

        // A provider takes the parametric section's place.
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        c.setProvider(&p);
        QVERIFY(!c.parametricSection());
        QCOMPARE(c.provider(), &p);
    }

    void dimensionHandlesReportDrags()
    {
        using openswmmvis::sectionview::ParametricSection;
        // A circle 2 m across: its handle is the crown.
        ParametricSection s;
        s.setGeometry(SWMM_XSECT_CIRCULAR, 2.0, 0.0, 0.0, 0.0, true);
        SectionGeometryCanvas c;
        c.resize(400, 400);
        c.setParametricSection(&s);
        c.show();
        c.zoomToExtents();
        QSignalSpy dragged(&c, &SectionGeometryCanvas::dimensionDragged);
        QSignalSpy finished(&c, &SectionGeometryCanvas::dimensionDragFinished);
        const double pixel = 1.0 / c.pixelsPerUnit();
        const QPointF crown = c.mapFromModel({0.0, 2.0});

        // Hovering the crown offers a vertical drag.
        mouse(&c, QEvent::MouseMove, crown, Qt::NoButton, Qt::NoButton);
        QCOMPARE(c.cursor().shape(), Qt::SizeVerCursor);

        // Dragged up to 2.5 m: the canvas reports the diameter there, and leaves the section to
        // the host.
        dragTo(&c, crown, c.mapFromModel({0.0, 2.5}));
        QVERIFY(dragged.size() >= 1);
        QCOMPARE(dragged.last().at(0).toInt(), 1);
        QVERIFY2(std::abs(dragged.last().at(1).toDouble() - 2.5) <= pixel,
                 qPrintable(QString::number(dragged.last().at(1).toDouble())));
        QCOMPARE(finished.size(), 1);
        QCOMPARE(finished.last().at(0).toInt(), 1);
        QCOMPARE(finished.last().at(1).toDouble(), 2.0);
        QCOMPARE(s.geom(1), 2.0);

        // Esc during a drag reports the start again, and the release finishes nothing.
        dragged.clear();
        mouse(&c, QEvent::MouseButtonPress, crown, Qt::LeftButton, Qt::LeftButton);
        mouse(&c, QEvent::MouseMove, c.mapFromModel({0.0, 2.6}), Qt::NoButton, Qt::LeftButton);
        QTest::keyClick(&c, Qt::Key_Escape);
        QCOMPARE(dragged.last().at(0).toInt(), 1);
        QCOMPARE(dragged.last().at(1).toDouble(), 2.0);
        mouse(&c, QEvent::MouseButtonRelease, c.mapFromModel({0.0, 2.6}), Qt::LeftButton,
              Qt::NoButton);
        QCOMPARE(finished.size(), 1);

        // A press away from the handles drags nothing.
        dragged.clear();
        dragTo(&c, c.mapFromModel({0.3, 1.0}), c.mapFromModel({0.6, 1.4}));
        QVERIFY(dragged.isEmpty());

        // A trapezoid 1 m deep with a 2 m bed and slopes 1 and 2 is 2.5 m from the centerline at
        // its top: its left corner, dragged out to 3 m, makes the left slope 2.
        s.setGeometry(SWMM_XSECT_TRAPEZOIDAL, 1.0, 2.0, 1.0, 2.0, true);
        c.zoomToExtents();
        const QPointF corner = c.mapFromModel({-2.5, 1.0});
        mouse(&c, QEvent::MouseMove, corner, Qt::NoButton, Qt::NoButton);
        QCOMPARE(c.cursor().shape(), Qt::SizeHorCursor);
        dragTo(&c, corner, c.mapFromModel({-3.0, 1.0}));
        QCOMPARE(dragged.last().at(0).toInt(), 3);
        QVERIFY2(std::abs(dragged.last().at(1).toDouble() - 2.0) <= 2.0 / c.pixelsPerUnit(),
                 qPrintable(QString::number(dragged.last().at(1).toDouble())));
        QCOMPARE(finished.last().at(0).toInt(), 3);
        QCOMPARE(finished.last().at(1).toDouble(), 1.0);

        // Values the engine refuses have no handles.
        s.setGeometry(SWMM_XSECT_CIRCULAR, 0.0, 0.0, 0.0, 0.0, true);
        dragged.clear();
        dragTo(&c, crown, c.mapFromModel({0.0, 2.5}));
        QVERIFY(dragged.isEmpty());
    }

    void filledPipeIsDrawnFromItsInvert()
    {
        using openswmmvis::sectionview::DiagramRole;
        using openswmmvis::sectionview::diagramFillColor;
        using openswmmvis::sectionview::ParametricSection;
        // A pipe 2 m across, filled 0.5 m deep: the engine's depths start at the fill.
        ParametricSection s;
        s.setGeometry(SWMM_XSECT_FILLED_CIRCULAR, 2.0, 0.5, 0.0, 0.0, true);
        QVERIFY(s.validation().ok());
        QCOMPARE(s.flowInvert(), 0.5);
        const QRectF flow = s.outline().boundingRect();
        QVERIFY(close(flow.top(), 0.5) && close(flow.bottom(), 2.0));
        // The fill below it: the circle up to 0.5, as wide there as the flow area's bed.
        const QRectF fill = s.fill().boundingRect();
        QVERIFY(close(fill.top(), 0.0) && close(fill.bottom(), 0.5));
        QVERIFY2(close(fill.width(), 2.0 * std::sqrt(0.75), 1e-3),
                 qPrintable(QString::number(fill.width())));
        ParametricSection plain;
        plain.setGeometry(SWMM_XSECT_CIRCULAR, 2.0, 0.0, 0.0, 0.0, true);
        QCOMPARE(plain.flowInvert(), 0.0);
        QVERIFY(plain.fill().isEmpty());

        SectionGeometryCanvas c;
        c.resize(400, 400);
        c.setParametricSection(&s);
        c.show();
        c.zoomToExtents();
        // The whole pipe is in view; the water stands on the fill.
        const QRectF inside = QRectF(c.rect()).adjusted(40.0, 40.0, -40.0, -40.0);
        QVERIFY(inside.contains(c.mapFromModel({0.0, 0.0})));
        QVERIFY(inside.contains(c.mapFromModel({0.0, 2.0})));
        c.setWaterDepth(0.5);
        QVERIFY(close(c.waterLevel(), 1.0));
        const QImage img = c.grab().toImage();
        const qreal dpr = img.devicePixelRatio();
        const auto at = [&](const QImage &image, double x, double y) {
            return image.pixelColor((c.mapFromModel({x, y}) * dpr).toPoint()).rgb();
        };
        QCOMPARE(at(img, 0.4, 0.2), diagramFillColor(DiagramRole::Soil, c.palette()).rgb());
        QCOMPARE(at(img, 0.4, 0.75), diagramFillColor(DiagramRole::Water, c.palette()).rgb());
        QCOMPARE(at(img, 0.4, 1.5), diagramFillColor(DiagramRole::Conduit, c.palette()).rgb());

        // The fill's handle at its top; a focused box accents it.
        QCOMPARE(at(img, 0.0, 0.5), c.palette().color(QPalette::Base).rgb());
        c.setAccentedSlot(2);
        QCOMPARE(c.accentedSlot(), 2);
        const QImage accented = c.grab().toImage();
        QCOMPARE(at(accented, 0.0, 0.5), c.palette().color(QPalette::Highlight).rgb());
        const QString dir = outDir();
        if (!dir.isEmpty()) {
            QDir().mkpath(dir);
            QVERIFY(img.save(QDir(dir).filePath(QStringLiteral("parametric_filled.png"))));
            QVERIFY(
                accented.save(QDir(dir).filePath(QStringLiteral("parametric_filled_fill.png"))));
            ParametricSection trapezoid;
            trapezoid.setGeometry(SWMM_XSECT_TRAPEZOIDAL, 1.0, 2.0, 1.0, 2.0, true);
            c.setParametricSection(&trapezoid);
            c.setAccentedSlot(1);
            QVERIFY(c.grab().save(QDir(dir).filePath(QStringLiteral("parametric_handles.png"))));
        }
    }

    void aSlotAccentsItsDimension()
    {
        using openswmmvis::sectionview::accentSlotDimension;
        using openswmmvis::sectionview::DiagramDim;
        using openswmmvis::sectionview::ParametricSection;
        using openswmmvis::sectionview::outlineBoundary;
        using openswmmvis::sectionview::sectionDimensions;
        // The texts of the dimensions \p slot accents.
        const auto accented = [](int shape, std::array<double, 4> g, int slot) {
            ParametricSection s;
            s.setGeometry(shape, g[0], g[1], g[2], g[3], true);
            QVector<DiagramDim> dims =
                sectionDimensions(outlineBoundary(s.outline()), s.isOpen(), 1.0, QString());
            accentSlotDimension(dims, shape, g, slot);
            QStringList texts;
            for (const DiagramDim &d : dims)
                if (d.accent)
                    texts << d.text;
            return texts;
        };
        // The depth is the height; a rectangle's slot 2 its width; a trapezoid's its bed.
        QCOMPARE(accented(SWMM_XSECT_RECT_OPEN, {1.5, 2.5, 0, 0}, 1), QStringList{"1.5"});
        QCOMPARE(accented(SWMM_XSECT_RECT_OPEN, {1.5, 2.5, 0, 0}, 2), QStringList{"2.5"});
        QCOMPARE(accented(SWMM_XSECT_TRAPEZOIDAL, {1, 2, 1, 2}, 2), QStringList{"2"});
        // Slopes, a fill and a force main's roughness have no dimension line.
        QVERIFY(accented(SWMM_XSECT_TRAPEZOIDAL, {1, 2, 1, 2}, 3).isEmpty());
        QVERIFY(accented(SWMM_XSECT_FILLED_CIRCULAR, {2, 0.5, 0, 0}, 2).isEmpty());
        // A filled pipe's height is its flow depth, not the diameter its crown sets.
        QVERIFY(accented(SWMM_XSECT_FILLED_CIRCULAR, {2, 0.5, 0, 0}, 1).isEmpty());
        QVERIFY(accented(SWMM_XSECT_FORCE_MAIN, {2, 130, 0, 0}, 2).isEmpty());
        QVERIFY(accented(SWMM_XSECT_RECT_OPEN, {1.5, 2.5, 0, 0}, 0).isEmpty());
    }

    // ── Any point source (Phase 5d-2a) ──────────────────────────────────────

    void canvasEditsAnyPointSource()
    {
        FakePoints f;
        QUndoStack stack;
        SectionGeometryCanvas c;
        c.resize(400, 400);
        SectionGeometryProvider polygon(QStringLiteral("SQ"));
        QVERIFY(polygon.setAllVertices(square()));
        c.setProvider(&polygon);
        QVERIFY(c.points() && c.provider() == &polygon);
        c.setPoints(&f); // in place of the provider
        c.setUndoStack(&stack);
        c.setSnapToGrid(false);
        c.setSnapToVertices(false);
        c.setSnapToAngles(false);
        c.show();
        c.zoomToExtents();
        QCOMPARE(c.points(), &f);
        QVERIFY(!c.provider());
        // Fitted to what is drawn, the mirrored wall included.
        QVERIFY(QRectF(c.rect()).contains(c.mapFromModel({-2.0, 3.0})));
        QVERIFY(c.mapFromModel({-2.0, 3.0}).x() < 0.25 * c.width());

        // A drag past the next vertex is held below it by the source, and is one step of its own.
        dragTo(&c, c.mapFromModel({1.5, 1.0}), c.mapFromModel({1.0, 5.0}));
        QVERIFY2(close(f.pts[1].y, 2.99), qPrintable(QString::number(f.pts[1].y)));
        QCOMPARE(stack.count(), 1);
        QCOMPARE(stack.text(0), QStringLiteral("fake move"));
        stack.undo();
        QVERIFY(closePt({f.pts[1].x, f.pts[1].y}, {1.5, 1.0}));
        // Esc puts a dragged vertex back, and nothing is pushed.
        mouse(&c, QEvent::MouseButtonPress, c.mapFromModel({1.5, 1.0}), Qt::LeftButton,
              Qt::LeftButton);
        mouse(&c, QEvent::MouseMove, c.mapFromModel({1.5, 2.0}), Qt::NoButton, Qt::LeftButton);
        QVERIFY(closePt({f.pts[1].x, f.pts[1].y}, {1.5, 2.0}, 1e-2));
        QTest::keyClick(&c, Qt::Key_Escape);
        QVERIFY(closePt({f.pts[1].x, f.pts[1].y}, {1.5, 1.0}));
        mouse(&c, QEvent::MouseButtonRelease, c.mapFromModel({1.5, 2.0}), Qt::LeftButton,
              Qt::NoButton);
        QCOMPARE(stack.index(), 0);

        // A move the source refuses is put back.
        f.refuseMove = true;
        dragTo(&c, c.mapFromModel({1.5, 1.0}), c.mapFromModel({1.5, 2.0}));
        QVERIFY(closePt({f.pts[1].x, f.pts[1].y}, {1.5, 1.0}));
        QCOMPARE(stack.index(), 0);
        f.refuseMove = false;

        // Only the source's vertices are handles and rows: its mirror image is not.
        dragTo(&c, c.mapFromModel({-1.5, 1.0}), c.mapFromModel({-1.0, 0.5}));
        QCOMPARE(stack.index(), 0);
        QCOMPARE(f.pts.size(), 3);
        c.setSelectedVertices({1, 4});
        QCOMPARE(c.selectedVertices(), QVector<int>{1});
        c.setSelectedVertices({});
        // The vertices end at the top: the boundary closing back to the first takes no vertex.
        doubleClick(&c, c.mapFromModel({1.25, 1.5}));
        QCOMPARE(stack.index(), 0);
        QCOMPARE(f.pts.size(), 3);

        // No arcs: the middle of an element bends nothing, and a double-click there inserts a
        // vertex through the source, selected.
        const QPointF middle = c.mapFromModel({1.0, 0.5});
        dragTo(&c, middle, middle + QPointF(0.0, 20.0));
        QCOMPARE(f.bulgeCalls, 0);
        QCOMPARE(stack.index(), 0);
        doubleClick(&c, middle);
        QCOMPARE(f.pts.size(), 4);
        QCOMPARE(stack.text(stack.index() - 1), QStringLiteral("fake insert"));
        QCOMPARE(c.selectedVertices(), QVector<int>{1});

        // The arrow keys move the selection by a grid step through the source.
        const double x = f.pts[1].x;
        QTest::keyClick(&c, Qt::Key_Right);
        QCOMPARE(stack.text(stack.index() - 1), QStringLiteral("fake nudge"));
        QVERIFY(close(f.pts[1].x, x + c.gridStep()));

        // Delete removes the selection through the source; the selection goes with it.
        QTest::keyClick(&c, Qt::Key_Delete);
        QCOMPARE(stack.text(stack.index() - 1), QStringLiteral("fake delete"));
        QCOMPARE(f.pts.size(), 3);
        QVERIFY(c.selectedVertices().isEmpty());

        // An insert the source refuses changes nothing.
        f.refuseInsert = true;
        const int steps = stack.count();
        doubleClick(&c, middle);
        QCOMPARE(stack.count(), steps);
        QCOMPARE(f.pts.size(), 3);
        QVERIFY(c.selectedVertices().isEmpty());

        // The boundary is drawn and filled, the mirrored wall too; a closed one's bed is a wall,
        // not a dashed top; no round handle sits halfway along an element.
        using openswmmvis::sectionview::DiagramRole;
        using openswmmvis::sectionview::diagramFillColor;
        using openswmmvis::sectionview::diagramStrokeColor;
        const QImage img = c.grab().toImage();
        const qreal dpr = img.devicePixelRatio();
        const QPointF inMirror = c.mapFromModel({-1.2, 1.8}) * dpr; // off the grid lines
        QCOMPARE(img.pixelColor(inMirror.toPoint()).rgb(),
                 diagramFillColor(DiagramRole::Conduit, c.palette()).rgb());
        QVERIFY(colorNear(img, c.mapFromModel({0.0, 0.0}),
                          diagramStrokeColor(DiagramRole::Conduit, c.palette())));
        QVERIFY(img.pixelColor((middle * dpr).toPoint()).rgb() !=
                c.palette().color(QPalette::Base).rgb());
        if (const QString dir = outDir(); !dir.isEmpty())
            QVERIFY(img.save(QDir(dir).filePath(QStringLiteral("point_source.png"))));
    }

    void aPolygonsOpenTopTakesNoVertexAndOutsideInsertsDropTheSelection()
    {
        SectionGeometryProvider chan(QStringLiteral("CH"));
        QVERIFY(chan.setAllVertices(channel()));
        QVERIFY(chan.setSectionFlags(1.0, true));
        QUndoStack stack;
        SectionGeometryCanvas c;
        setUp(c, &chan, &stack);
        // The open top is the free surface: it takes no vertex and does not bend.
        const QPointF top = c.mapFromModel({0.0, 4.8});
        doubleClick(&c, top);
        QCOMPARE(chan.vertexCount(), 4);
        dragTo(&c, top, top + QPointF(0.0, -30.0));
        QCOMPARE(chan.vertexAt(3).bulge, 0.0);
        QCOMPARE(stack.count(), 0);
        // A vertex added elsewhere (the table) moves the indices: the selection is dropped.
        c.setSelectedVertices({2});
        QCOMPARE(chan.insertVertex(1, {-1.0, 0.0, 0.0}), 1);
        QVERIFY(c.selectedVertices().isEmpty());
    }

    // ── Read-only ───────────────────────────────────────────────────────────

    void aReadOnlyCanvasShowsTheVerticesAndEditsNothing()
    {
        using openswmmvis::sectionview::DiagramRole;
        using openswmmvis::sectionview::diagramFillColor;
        using openswmmvis::sectionview::diagramStrokeColor;
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        QUndoStack stack;
        SectionGeometryCanvas c;
        setUp(c, &p, &stack);
        const auto vertices = [&p] {
            QVector<QPointF> out;
            for (int i = 0; i < p.vertexCount(); ++i)
                out << QPointF(p.vertexAt(i).x, p.vertexAt(i).y) << QPointF(p.vertexAt(i).bulge, 0);
            return out;
        };
        const QVector<QPointF> before = vertices();
        const QPointF bedMiddle = c.mapFromModel({0.5, 0.0});
        const QPointF corner = c.mapFromModel({1.0, 1.0});
        // Inside the section, under the bed's round handle and the corner's square handle.
        const QPointF inArcHandle = bedMiddle + QPointF(2.0, -2.5);
        const QPointF inCorner = corner + QPointF(-1.8, 1.8);
        const QImage editable = c.grab().toImage();
        const qreal dpr = editable.devicePixelRatio();
        const QRgb base = c.palette().color(QPalette::Base).rgb();
        QCOMPARE(editable.pixelColor((inArcHandle * dpr).toPoint()).rgb(), base);
        QCOMPARE(editable.pixelColor((inCorner * dpr).toPoint()).rgb(), base);

        QVERIFY(!c.isReadOnly());
        c.setSelectedVertices({2});
        c.setReadOnly(true);
        QVERIFY(c.isReadOnly());
        // A selection is for editing: none is left.
        QVERIFY(c.selectedVertices().isEmpty());

        // No gesture edits: a hover offers nothing, a click selects nothing, a drag moves
        // nothing, the bed's middle bends nothing, a double-click inserts nothing, and the keys
        // delete and nudge nothing, even with a selection set from outside.
        mouse(&c, QEvent::MouseMove, corner, Qt::NoButton, Qt::NoButton);
        QCOMPARE(c.cursor().shape(), Qt::ArrowCursor);
        click(&c, corner);
        QVERIFY(c.selectedVertices().isEmpty());
        click(&c, corner, Qt::ControlModifier);
        QVERIFY(c.selectedVertices().isEmpty());
        dragTo(&c, corner, c.mapFromModel({1.5, 1.5}));
        dragTo(&c, bedMiddle, c.mapFromModel({0.5, -0.25}));
        doubleClick(&c, c.mapFromModel({0.25, 0.0}));
        c.setSelectedVertices({1});
        QTest::keyClick(&c, Qt::Key_Right);
        QTest::keyClick(&c, Qt::Key_Up);
        QTest::keyClick(&c, Qt::Key_Delete);
        QTest::keyClick(&c, Qt::Key_Backspace);
        QCOMPARE(vertices(), before);
        QCOMPARE(stack.count(), 0);

        // The vertices are drawn as points, not handles: no round handle on the bed, a dot at
        // the corner.
        c.setSelectedVertices({});
        const QImage shown = c.grab().toImage();
        QCOMPARE(shown.pixelColor((inArcHandle * dpr).toPoint()).rgb(),
                 diagramFillColor(DiagramRole::Conduit, c.palette()).rgb());
        QVERIFY(countNear(shown, QRectF(corner - QPointF(2.0, 2.0), QSizeF(4.0, 4.0)),
                          diagramStrokeColor(DiagramRole::Conduit, c.palette())) >= 12);
        if (const QString dir = outDir(); !dir.isEmpty())
            QVERIFY(shown.save(QDir(dir).filePath(QStringLiteral("read_only.png"))));

        // The view still zooms, pans and fits.
        const double fitted = c.pixelsPerUnit();
        const QPointF origin = c.mapFromModel({0.0, 0.0});
        QWheelEvent wheel(QPointF(200, 200), c.mapToGlobal(QPointF(200, 200)), QPoint(),
                          QPoint(0, 120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(&c, &wheel);
        QVERIFY(c.pixelsPerUnit() > fitted);
        const QPointF zoomed = c.mapFromModel({0.0, 0.0});
        mouse(&c, QEvent::MouseButtonPress, QPointF(100, 100), Qt::MiddleButton, Qt::MiddleButton);
        mouse(&c, QEvent::MouseMove, QPointF(130, 120), Qt::NoButton, Qt::MiddleButton);
        mouse(&c, QEvent::MouseButtonRelease, QPointF(130, 120), Qt::MiddleButton, Qt::NoButton);
        QVERIFY(closePt(c.mapFromModel({0.0, 0.0}), zoomed + QPointF(30.0, 20.0), 1e-6));
        doubleClick(&c, QPointF(50, 50), Qt::MiddleButton);
        QVERIFY(closePt(c.mapFromModel({0.0, 0.0}), origin, 1e-6));
        QCOMPARE(c.pixelsPerUnit(), fitted);

        // Editable again, the same drag moves the corner.
        c.setReadOnly(false);
        dragTo(&c, corner, c.mapFromModel({1.5, 1.5}));
        QCOMPARE(stack.count(), 1);
    }

    void aReadOnlyCanvasDragsNoDimensionOrMarker()
    {
        // A parametric section's dimension handles: no drag is reported, no diamond is drawn.
        using openswmmvis::sectionview::ParametricSection;
        ParametricSection s;
        s.setGeometry(SWMM_XSECT_CIRCULAR, 2.0, 0.0, 0.0, 0.0, true);
        SectionGeometryCanvas c;
        c.resize(400, 400);
        c.setParametricSection(&s);
        c.show();
        c.zoomToExtents();
        QSignalSpy dragged(&c, &SectionGeometryCanvas::dimensionDragged);
        QSignalSpy finished(&c, &SectionGeometryCanvas::dimensionDragFinished);
        const QPointF crown = c.mapFromModel({0.0, 2.0});
        const QPointF inDiamond = crown + QPointF(0.0, 2.0); // inside the pipe
        const QImage editable = c.grab().toImage();
        const qreal dpr = editable.devicePixelRatio();
        const QRgb base = c.palette().color(QPalette::Base).rgb();
        QCOMPARE(editable.pixelColor((inDiamond * dpr).toPoint()).rgb(), base);
        c.setReadOnly(true);
        mouse(&c, QEvent::MouseMove, crown, Qt::NoButton, Qt::NoButton);
        QCOMPARE(c.cursor().shape(), Qt::ArrowCursor);
        dragTo(&c, crown, c.mapFromModel({0.0, 2.5}));
        QVERIFY(dragged.isEmpty());
        QVERIFY(finished.isEmpty());
        QVERIFY(c.grab().toImage().pixelColor((inDiamond * dpr).toPoint()).rgb() != base);
        c.setReadOnly(false);
        dragTo(&c, crown, c.mapFromModel({0.0, 2.5}));
        QVERIFY(!dragged.isEmpty());

        // A point source's marker and dimension handle: neither moves, no diamond is drawn.
        FakePoints f;
        f.fakeMarkers = {{-1.0, 7.0, QStringLiteral("Left bank")}};
        f.fakeDimensions = {{QPointF(-1.75, 2.5), Qt::Horizontal, 3.0, QStringLiteral("Width")}};
        QUndoStack stack;
        SectionGeometryCanvas pc;
        pc.resize(400, 400);
        pc.setPoints(&f);
        pc.setUndoStack(&stack);
        pc.show();
        pc.zoomToExtents();
        const QPointF bank = pc.mapFromModel({-1.0, 1.5});
        const QPointF handle = pc.mapFromModel({-1.75, 2.5});
        pc.setReadOnly(true);
        mouse(&pc, QEvent::MouseMove, bank, Qt::NoButton, Qt::NoButton);
        QCOMPARE(pc.cursor().shape(), Qt::ArrowCursor);
        mouse(&pc, QEvent::MouseMove, handle, Qt::NoButton, Qt::NoButton);
        QCOMPARE(pc.cursor().shape(), Qt::ArrowCursor);
        dragTo(&pc, bank, bank + QPointF(30.0, 0.0));
        dragTo(&pc, handle, handle + QPointF(-30.0, 0.0));
        QCOMPARE(f.markerCalls, 0);
        QCOMPARE(f.dimensionCalls, 0);
        QCOMPARE(stack.count(), 0);
        const QImage shown = pc.grab().toImage();
        QVERIFY(shown.pixelColor((handle * shown.devicePixelRatio()).toPoint()).rgb() !=
                pc.palette().color(QPalette::Base).rgb());
        pc.setReadOnly(false);
        dragTo(&pc, bank, bank + QPointF(30.0, 0.0));
        dragTo(&pc, handle, handle + QPointF(-30.0, 0.0));
        QVERIFY(f.markerCalls > 0);
        QVERIFY(f.dimensionCalls > 0);
    }

    // ── A pinned ratio ──────────────────────────────────────────────────────

    void aPinnedRatioHoldsUntilItIsCleared()
    {
        // 40 across and 1 deep: drawn at 10:1 unless a ratio is pinned.
        const QVector<SectionVertex> flat{
            {0.0, 0.0, 0.0}, {40.0, 0.0, 0.0}, {40.0, 1.0, 0.0}, {0.0, 1.0, 0.0}};
        SectionGeometryProvider p(QStringLiteral("FLAT"));
        QVERIFY(p.setAllVertices(flat));
        SectionGeometryCanvas c;
        setUp(c, &p, nullptr);
        QCOMPARE(c.verticalExaggeration(), 10.0);
        const auto drawnRatio = [&c] {
            const QPointF o = c.mapFromModel({0, 0});
            return (o.y() - c.mapFromModel({0, 1}).y()) / (c.mapFromModel({1, 0}).x() - o.x());
        };

        // Pinned at 1:1, the true shape, fitted at once: as tall as wide, all of it in view.
        c.setVerticalExaggeration(1.0);
        QCOMPARE(c.verticalExaggeration(), 1.0);
        QVERIFY(close(drawnRatio(), 1.0));
        QVERIFY(c.rect().contains(c.mapFromModel({0, 0}).toPoint()));
        QVERIFY(c.rect().contains(c.mapFromModel({40, 1}).toPoint()));

        // Held through a refit, another pane and another section.
        c.zoomToExtents();
        QCOMPARE(c.verticalExaggeration(), 1.0);
        c.resize(600, 300);
        c.zoomToExtents();
        QCOMPARE(c.verticalExaggeration(), 1.0);
        QVERIFY(p.setVertexAt(2, 40.0, 4.0) && p.setVertexAt(3, 0.0, 4.0));
        c.zoomToExtents();
        QCOMPARE(c.verticalExaggeration(), 1.0);

        // Any ratio, even on a section that is not flat: fitted as drawn.
        QVERIFY(p.setAllVertices(square(2.0)));
        c.setVerticalExaggeration(5.0);
        QCOMPARE(c.verticalExaggeration(), 5.0);
        QVERIFY(close(drawnRatio(), 5.0));
        QVERIFY(c.rect().contains(c.mapFromModel({0, 0}).toPoint()));
        QVERIFY(c.rect().contains(c.mapFromModel({2, 2}).toPoint()));

        // Cleared by 0, a negative or a non-finite ratio: the section's own again.
        QVERIFY(p.setAllVertices(flat));
        c.setVerticalExaggeration(0.0);
        QCOMPARE(c.verticalExaggeration(), 10.0);
        c.setVerticalExaggeration(2.0);
        c.setVerticalExaggeration(-1.0);
        QCOMPARE(c.verticalExaggeration(), 10.0);
        c.setVerticalExaggeration(2.0);
        c.setVerticalExaggeration(std::numeric_limits<double>::quiet_NaN());
        QCOMPARE(c.verticalExaggeration(), 10.0);
    }
};

QTEST_MAIN(TestSectionGeometryCanvas)
#include "test_section_geometry_canvas.moc"
