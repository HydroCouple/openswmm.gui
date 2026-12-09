/**
 * @file      test_scene_meshlabels.cpp
 * @brief     Phase D, D4 (owner 2026-12-09, "Paint into drape"): the 2D results' value labels in
 *            the 3D view (workplans/3D_GLOBE_VIEWER_VIEW_TAB_AND_DATUM_2026-12-09.md, "D4 design").
 * @details   The scalar rows' labels are placed by 2D's placeResultScalarLabels through a
 *            projector (the same boxes as through a transform; a label hidden by the terrain
 *            leaves its room); the depth isoline row's lines are marched per triangle and chained
 *            per level, and labeled along them as 2D does (every 250 px, turned to the line,
 *            nothing on short stretches, at most 400); a crowded view draws none; the text paints
 *            as 2D rasterises it. Images go to tests/output/globe3d/mesh-labels.
 * @author    Caleb Buahin
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "render/resultscalargeometry.h"
#include "scene/meshlabels.h"
#include "scene/meshsnapshot.h"

#include <QDir>
#include <QImage>
#include <QPainter>
#include <QTest>

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <vector>

using namespace openswmmvis::scene;
using OpenSWMM::Render::ResultScalarGeometry;
using OpenSWMM::Render::ResultScalarPlacedLabel;

namespace
{

QString outputDir()
{
    const QString dir = QStringLiteral(SWMMVIS_GLOBE_TEST_OUTPUT "/mesh-labels");
    QDir().mkpath(dir);
    return dir;
}

std::optional<QPointF> identity(const QPointF &scene)
{
    return scene;
}

QFont boldFont(double fontPt)
{
    QFont font;
    font.setBold(true);
    font.setPointSizeF(fontPt);
    return font;
}

/*! \brief A snapshot of one set over a mesh of \p cells cells in \p bounds. */
MeshLabelsSnapshot snapshotOf(MeshLabelSet set, double cells = 10.0,
                              const QRectF &bounds = QRectF(-1e6, -1e6, 2e6, 2e6))
{
    MeshLabelsSnapshot labels;
    labels.sets.push_back(std::move(set));
    labels.cells = cells;
    labels.bounds = bounds;
    return labels;
}

/*! \brief An along-line set of \p levels in the given text style. */
MeshLabelSet alongLines(std::vector<MeshLevelChains> levels, double fontPt = 9.0, int decimals = 2)
{
    MeshLabelSet set;
    set.kind = MeshLabelSet::Kind::AlongLines;
    set.levels = std::move(levels);
    set.color = QColor(0, 0, 255);
    set.opacity = 0.75;
    set.fontPt = fontPt;
    set.halo = false;
    set.decimals = decimals;
    return set;
}

/*! \brief A straight chain from \p a to \p b. */
QPolygonF line(QPointF a, QPointF b)
{
    return QPolygonF({a, b});
}

bool near(const QPointF &a, const QPointF &b, double tolerance = 1e-6)
{
    return QLineF(a, b).length() <= tolerance;
}

QString pointName(const QPointF &p)
{
    return QStringLiteral("(%1, %2)").arg(p.x()).arg(p.y());
}

/*! \brief The painted pixels' bounds in \p image (alpha over \p threshold). */
QRect paintedBounds(const QImage &image, int threshold = 40)
{
    QRect bounds;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            if (qAlpha(image.pixel(x, y)) > threshold)
                bounds |= QRect(x, y, 1, 1);
    return bounds;
}

/*! \brief \p label painted alone on a transparent \p size image. */
QImage painted(const PlacedMeshLabel &label, QSize size = QSize(160, 160))
{
    QImage image(size, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    paintMeshLabels(painter, {label});
    painter.end();
    return image;
}

} // namespace

class TestSceneMeshLabels : public QObject
{
    Q_OBJECT

private slots:
    void projectorPlacementIsThe2DOne()
    {
        ResultScalarGeometry geometry;
        geometry.labels = {{QPointF(10, 10), 1.25, 0},
                           {QPointF(12, 10), 2.5, 1},
                           {QPointF(60, 40), 3.75, 2},
                           {QPointF(500, 500), 4.0, 3}};
        geometry.contours = {{QPointF(0, 10), QPointF(20, 10), 1.0},
                             {QPointF(30, 40), QPointF(50, 40), 2.0}};
        QTransform transform;
        transform.translate(50, 30);
        transform.scale(3, 2);
        const QRectF viewport(0, 0, 400, 300);
        for (const bool contours : {false, true}) {
            const auto byTransform = OpenSWMM::Render::placeResultScalarLabels(
                geometry, transform, viewport, boldFont(9), 2, QStringLiteral("m"), contours);
            const auto byProjector = OpenSWMM::Render::placeResultScalarLabels(
                geometry,
                [&](const QPointF &scene) -> std::optional<QPointF> {
                    return transform.map(scene);
                },
                viewport, boldFont(9), 2, QStringLiteral("m"), contours);
            QCOMPARE(byProjector.size(), byTransform.size());
            // Cells: the second overlaps the first, the last is out of the view.
            QCOMPARE(byTransform.size(), 2);
            for (qsizetype i = 0; i < byTransform.size(); ++i) {
                QCOMPARE(byProjector[i].text, byTransform[i].text);
                QCOMPARE(byProjector[i].rect, byTransform[i].rect);
            }
        }
        // A point the projector does not draw is skipped, and its room goes to the next.
        const auto skipped = OpenSWMM::Render::placeResultScalarLabels(
            geometry,
            [&](const QPointF &scene) -> std::optional<QPointF> {
                if (scene == QPointF(10, 10))
                    return std::nullopt;
                return transform.map(scene);
            },
            viewport, boldFont(9), 2, QStringLiteral("m"), false);
        QVERIFY(!skipped.isEmpty());
        QCOMPARE(skipped.front().text, QStringLiteral("2.50 [m]"));
        // A row's contour labels go through it as contour labels: the lines' levels.
        MeshLabelSet set;
        set.kind = MeshLabelSet::Kind::Contours;
        set.geometry = std::make_shared<const ResultScalarGeometry>(geometry);
        set.units = QStringLiteral("m");
        const MeshLabelsSnapshot labels = snapshotOf(set);
        const auto placed = placeMeshLabels(labels, labels.bounds, identity, {}, QRectF());
        QCOMPARE(int(placed.size()), 2);
        QCOMPARE(placed[0].text, QStringLiteral("1.00 [m]"));
        QCOMPARE(placed[0].center, QPointF(10, 10));
        QCOMPARE(placed[1].text, QStringLiteral("2.00 [m]"));
    }

    void aHiddenLabelLeavesItsRoom()
    {
        ResultScalarGeometry geometry;
        geometry.labels = {
            {QPointF(10, 10), 1.0, 0}, {QPointF(12, 10), 2.0, 1}, {QPointF(14, 10), 3.0, 2}};
        int asked = 0;
        const auto placed = OpenSWMM::Render::placeResultScalarLabels(
            geometry, identity, QRectF(), boldFont(9), 2, QStringLiteral("m"), false, 256,
            [&](const QPointF &scene) {
                ++asked;
                return scene != QPointF(10, 10);
            });
        QCOMPARE(placed.size(), 1);
        QCOMPARE(placed.front().text, QStringLiteral("2.00 [m]"));
        // Asked only for a box that fits: the first (hidden) and the second (placed); the third
        // overlaps the second and is never asked (the test is costly in 3D).
        QCOMPARE(asked, 2);
    }

    void isolinesChainAcrossTriangles()
    {
        // A 2 x 2 square, two triangles, the value its x; a third triangle with a NaN corner.
        MeshFieldLayer lines;
        lines.kind = MeshFieldLayer::Kind::Isolines;
        lines.levels = {0.5, 1.0, 3.0};
        constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
        lines.values = {{0.f, 2.f, 2.f}, {0.f, 2.f, 0.f}, {2.f, kNaN, 4.f}};
        const std::vector<std::array<QPointF, 3>> corners = {
            {QPointF(0, 0), QPointF(2, 0), QPointF(2, 2)},
            {QPointF(0, 0), QPointF(2, 2), QPointF(0, 2)},
            {QPointF(2, 0), QPointF(4, 0), QPointF(4, 2)}};
        const std::vector<MeshLevelChains> chains = chainIsolines(lines, corners);
        QCOMPARE(int(chains.size()), 2); // 3.0 crosses only the NaN triangle
        for (const auto &[level, x] : {std::pair{0, 0.5}, std::pair{1, 1.0}}) {
            QCOMPARE(chains[std::size_t(level)].level, x);
            QCOMPARE(chains[std::size_t(level)].chains.size(), 1);
            QPolygonF chain = chains[std::size_t(level)].chains.front();
            QCOMPARE(chain.size(), 3); // across the shared diagonal
            std::sort(chain.begin(), chain.end(),
                      [](const QPointF &a, const QPointF &b) { return a.y() < b.y(); });
            QVERIFY2(near(chain[0], QPointF(x, 0)) && near(chain[1], QPointF(x, x)) &&
                         near(chain[2], QPointF(x, 2)),
                     qPrintable(pointName(chain[0]) + pointName(chain[1]) + pointName(chain[2])));
        }
        MeshFieldLayer colors = lines;
        colors.kind = MeshFieldLayer::Kind::Colors;
        QVERIFY(chainIsolines(colors, corners).empty());
    }

    void alongLineLabelsAreSpacedAndTurned()
    {
        const QPolygonF east({QPointF(100, 100), QPointF(600, 100), QPointF(1100, 100)});
        const QPointF from(400, 400);
        const QPointF to(100, 100);
        const MeshLabelsSnapshot labels =
            snapshotOf(alongLines({{1.5, {east}}, {2.5, {line(from, to)}}}));
        const QRectF viewport(0, 0, 2000, 2000);
        const auto placed = placeMeshLabels(labels, labels.bounds, identity, {}, viewport);
        QCOMPARE(int(placed.size()), 6);
        // Every 250 px from max(125, the label's width): 125, 375, 625, 875 along the first.
        QVERIFY(meshLabelSize(QStringLiteral("1.50"), 9.0).width() < 125.0);
        for (int i = 0; i < 4; ++i) {
            const PlacedMeshLabel &label = placed[std::size_t(i)];
            QCOMPARE(label.text, QStringLiteral("1.50"));
            QVERIFY2(near(label.center, QPointF(225 + 250 * i, 100)),
                     qPrintable(pointName(label.center)));
            QCOMPARE(label.angle, 0.0);
            QCOMPARE(label.color, QColor(0, 0, 255));
            QCOMPARE(label.opacity, 0.75);
            QCOMPARE(label.fontPt, 9.0);
            QCOMPARE(label.halo, false);
        }
        // Up and to the left (-135 degrees) reads turned to 45.
        const QPointF unit = (to - from) / QLineF(from, to).length();
        for (int i = 0; i < 2; ++i) {
            const PlacedMeshLabel &label = placed[std::size_t(4 + i)];
            QCOMPARE(label.text, QStringLiteral("2.50"));
            QVERIFY2(near(label.center, from + unit * (125 + 250 * i), 1e-9),
                     qPrintable(pointName(label.center)));
            QVERIFY2(std::abs(label.angle - 45.0) < 1e-9, qPrintable(QString::number(label.angle)));
        }
        // A label the terrain hides is skipped; the others keep their places.
        const auto shown = placeMeshLabels(
            labels, labels.bounds, identity, [](const QPointF &scene) { return scene.x() >= 300; },
            viewport);
        QCOMPARE(int(shown.size()), 4);
        QVERIFY(near(shown[0].center, QPointF(475, 100)));
        QVERIFY(near(shown[3].center, from + unit * 125, 1e-9));
        // At most 400 along one row's lines, over all its levels.
        const MeshLabelsSnapshot many =
            snapshotOf(alongLines({{1.0, {line(QPointF(0, 0), QPointF(200000, 0))}},
                                   {2.0, {line(QPointF(0, 50), QPointF(2000, 50))}}}));
        QCOMPARE(int(placeMeshLabels(many, many.bounds, identity, {}, QRectF()).size()),
                 kMaxLineLabels);
    }

    void shortChainsAreNotLabeled()
    {
        // A wide label (over half the spacing), so the first lies its width in.
        const double width = meshLabelSize(QStringLiteral("1.500000"), 40.0).width();
        QVERIFY2(width > kLineLabelSpacing * 0.5, qPrintable(QString::number(width)));
        const auto along = [&](double length) {
            const MeshLabelsSnapshot labels =
                snapshotOf(alongLines({{1.5, {line(QPointF(0, 0), QPointF(length, 0))}}}, 40.0, 6));
            return placeMeshLabels(labels, labels.bounds, identity, {}, QRectF());
        };
        QVERIFY(along(1.4 * width).empty());
        const auto one = along(1.6 * width);
        QCOMPARE(int(one.size()), 1);
        QVERIFY2(near(one.front().center, QPointF(width, 0)),
                 qPrintable(pointName(one.front().center)));
        // A chain the view does not draw in the middle splits into two short stretches.
        QPolygonF chain;
        for (int i = 0; i <= 4; ++i)
            chain << QPointF(0.8 * width * i, 0);
        const MeshLabelsSnapshot split = snapshotOf(alongLines({{1.5, {chain}}}, 40.0, 6));
        QVERIFY(!placeMeshLabels(split, split.bounds, identity, {}, QRectF()).empty());
        const auto hidden = [&](const QPointF &scene) -> std::optional<QPointF> {
            if (near(scene, chain[2]))
                return std::nullopt;
            return scene;
        };
        QVERIFY(placeMeshLabels(split, split.bounds, hidden, {}, QRectF()).empty());
    }

    void aCrowdedViewDrawsNoLabels()
    {
        MeshLabelSet set;
        set.kind = MeshLabelSet::Kind::Cells;
        auto geometry = std::make_shared<ResultScalarGeometry>();
        geometry->labels = {{QPointF(100, 100), 1.0, 0}};
        set.geometry = geometry;
        set.color = Qt::black;
        const MeshLabelsSnapshot labels = snapshotOf(set, 100000.0, QRectF(0, 0, 1000, 1000));
        int asked = 0;
        const auto counted = [&](const QPointF &scene) -> std::optional<QPointF> {
            ++asked;
            return scene;
        };
        const auto placedIn = [&](const QRectF &footprint) {
            return int(placeMeshLabels(labels, footprint, counted, {}, QRectF()).size());
        };
        // The whole mesh in view: 100,000 cells.
        QCOMPARE(placedIn(QRectF(0, 0, 1000, 1000)), 0);
        QCOMPARE(asked, 0);
        QCOMPARE(placedIn(QRectF(0, 0, 800, 800)), 0);         // 64,000
        QCOMPARE(placedIn(QRectF(0, 0, 1000, 500)), 1);        // 50,000: still labeled
        QCOMPARE(placedIn(QRectF(-500, -500, 1000, 1000)), 1); // 25,000
        // A point outside the view is not projected.
        asked = 0;
        QCOMPARE(placedIn(QRectF(500, 500, 500, 500)), 0);
        QCOMPARE(asked, 0);
    }

    void labelsPaintTheirText()
    {
        PlacedMeshLabel label;
        label.text = QStringLiteral("8888");
        label.center = QPointF(80, 80);
        label.color = QColor(255, 0, 0);
        label.fontPt = 12.0;
        label.halo = false;
        const QImage flat = painted(label);
        const QRect wide = paintedBounds(flat);
        QVERIFY2(wide.width() > wide.height(),
                 qPrintable(QStringLiteral("%1 x %2").arg(wide.width()).arg(wide.height())));
        QVERIFY2(near(QRectF(wide).center(), label.center, 4.0),
                 qPrintable(pointName(QRectF(wide).center())));
        int red = 0;
        int white = 0;
        int maxAlpha = 0;
        const auto count = [&](const QImage &image) {
            red = white = maxAlpha = 0;
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x) {
                    const QColor p = image.pixelColor(x, y); // unpremultiplied
                    maxAlpha = std::max(maxAlpha, p.alpha());
                    if (p.alpha() > 200 && p.red() > 200 && p.green() < 60)
                        ++red;
                    // The halo's band is 1.5 px, filtered at the label's half-pixel offset.
                    if (p.alpha() > 100 && p.red() > 230 && p.green() > 230 && p.blue() > 230)
                        ++white;
                }
        };
        count(flat);
        QVERIFY(red > 0);
        QCOMPARE(white, 0);
        label.halo = true;
        const QImage haloed = painted(label);
        count(haloed);
        QVERIFY2(white > 0, "the halo is white around the text");
        haloed.save(outputDir() + QStringLiteral("/label-halo.png"));
        // Turned with the line.
        label.angle = 90.0;
        const QRect tall = paintedBounds(painted(label));
        QVERIFY2(tall.height() > tall.width(),
                 qPrintable(QStringLiteral("%1 x %2").arg(tall.width()).arg(tall.height())));
        // At its opacity, the halo and the text as one image (never the halo through the text).
        label.angle = 0.0;
        label.opacity = 0.5;
        count(painted(label));
        QVERIFY2(maxAlpha >= 120 && maxAlpha <= 135, qPrintable(QString::number(maxAlpha)));
    }
};

QTEST_MAIN(TestSceneMeshLabels)
#include "test_scene_meshlabels.moc"
