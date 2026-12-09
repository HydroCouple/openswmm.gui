/**
 * @file      test_scene_meshdrape.cpp
 * @brief     Mesh drape (owner 2026-12-09, workplans/3D_GLOBE_VIEWER_VIEW_TAB_AND_DATUM_2026-12-09.md,
 *            section "Mesh drape"): the 2D mesh painted onto the globe's imagery tiles.
 * @details   Two 10 m squares side by side, two triangles each, in EPSG:32632. A tile around them
 *            is rendered the way BasemapTileSource composes a drawn layer, and its pixels must show
 *            what the 3D cell pass shows: the cell colors, the edges, the selection's fill and
 *            outline and the vertex markers; edges fade and markers wait for 2D's gate when the
 *            cells shrink; a tile off the mesh is empty. Images go to tests/output/globe3d/
 *            mesh-drape.
 * @author    Caleb Buahin
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "map/spatialreferencesystem.h"
#include "render/markershape.h"
#include "scene/geoframe.h"
#include "scene/meshdrape.h"
#include "scene/meshpass.h"
#include "scene/meshsnapshot.h"
#include "scene/scenemath.h"
#include "scene/tilepyramid.h"

#include <QDir>
#include <QImage>
#include <QTest>

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

using namespace openswmmvis::scene;

namespace
{

constexpr double kX0 = 500000.0;  ///< EPSG:32632 easting of the mesh's southwest corner.
constexpr double kY0 = 6100000.0; ///< EPSG:32632 northing of the mesh's southwest corner.
constexpr double kSide = 10.0;    ///< A cell's side, meters.
constexpr int kSize = 256;        ///< The tile's edge, pixels.

const QColor kRed(255, 0, 0);
const QColor kGreen(0, 160, 0);

QString outputDir()
{
    const QString dir = QStringLiteral(SWMMVIS_GLOBE_TEST_OUTPUT "/mesh-drape");
    QDir().mkpath(dir);
    return dir;
}

/*! \brief Vertex (i, j) of the 3 x 2 grid: i east, j north. */
int vid(int i, int j)
{
    return j * 3 + i;
}

/*! \brief The two squares: cell 0 west, cell 1 east; each split along its southwest diagonal. */
MeshTopology twoSquares()
{
    MeshTopology topology;
    for (int j = 0; j <= 1; ++j)
        for (int i = 0; i <= 2; ++i) {
            topology.scene.append(QPointF(kX0 + i * kSide, -(kY0 + j * kSide))); // y down
            topology.bed.push_back(20.0);
        }
    for (int c = 0; c < 2; ++c) {
        topology.cellTriangle0.push_back(int(topology.triangles.size()));
        topology.triangles.push_back({vid(c, 0), vid(c + 1, 0), vid(c + 1, 1)});
        topology.triangles.push_back({vid(c, 0), vid(c + 1, 1), vid(c, 1)});
        topology.triangleCell.push_back(c);
        topology.triangleCell.push_back(c);
    }
    topology.cellTriangle0.push_back(int(topology.triangles.size()));
    // Each cell's sides in order, the first writer keeping a shared one (C6b's walk).
    topology.edges = {{vid(0, 0), vid(1, 0)}, {vid(1, 0), vid(1, 1)}, {vid(1, 1), vid(0, 1)},
                      {vid(0, 1), vid(0, 0)}, {vid(1, 0), vid(2, 0)}, {vid(2, 0), vid(2, 1)},
                      {vid(2, 1), vid(1, 1)}};
    topology.cellCount = 2;
    topology.geomRevision = 7;
    return topology;
}

quint32 pack(const QColor &c)
{
    return quint32(c.red()) | (quint32(c.green()) << 8) | (quint32(c.blue()) << 16) |
           (quint32(c.alpha()) << 24);
}

/*! \brief A square tile (in Web Mercator) centered on a canvas point, \p half degrees each way. */
TileBounds squareAround(const GeoFrame &frame, double x, double y, double half)
{
    double lon = 0.0;
    double lat = 0.0;
    frame.canvasToGeodetic(x, y, lon, lat);
    const double mercator = std::asinh(std::tan(lat * kDegree));
    const auto latOf = [](double m) { return std::atan(std::sinh(m)) / kDegree; };
    return TileBounds{lon - half, latOf(mercator - half * kDegree), lon + half,
                      latOf(mercator + half * kDegree)};
}

/*! \brief The pixel of canvas point (x, y) in a tile rendered over \p b. */
QPoint pixelOf(const GeoFrame &frame, const TileBounds &b, double x, double y)
{
    double lon = 0.0;
    double lat = 0.0;
    frame.canvasToGeodetic(x, y, lon, lat);
    const auto mercator = [](double latDeg) { return std::asinh(std::tan(latDeg * kDegree)); };
    const double px = (lon - b.west) / (b.east - b.west) * kSize;
    const double py =
        (mercator(b.north) - mercator(lat)) / (mercator(b.north) - mercator(b.south)) * kSize;
    return QPoint(int(std::floor(px)), int(std::floor(py)));
}

int distance(const QColor &a, const QColor &b)
{
    return std::max({std::abs(a.red() - b.red()), std::abs(a.green() - b.green()),
                     std::abs(a.blue() - b.blue()), std::abs(a.alpha() - b.alpha())});
}

QString name(const QColor &c)
{
    return c.name(QColor::HexArgb);
}

} // namespace

class TestSceneMeshDrape : public QObject
{
    Q_OBJECT

    std::unique_ptr<SpatialReferenceSystem> m_srs;
    std::unique_ptr<GeoFrame> m_frame;

    /*! \brief Cell 0 red, cell 1 no color; black edges 2 px wide; cell 1 selected. */
    std::shared_ptr<MeshColorsSnapshot> colors() const
    {
        auto colors = std::make_shared<MeshColorsSnapshot>();
        colors->cellCount = 2;
        colors->colors = {pack(kRed), 0u};
        colors->edgeWidth = 2.0;
        colors->edgeColor = QColor(0, 0, 0);
        return colors;
    }
    std::shared_ptr<MeshSelectionSnapshot> selection() const
    {
        auto selection = std::make_shared<MeshSelectionSnapshot>();
        selection->cellCount = 2;
        selection->flags = {0, 1};
        selection->selectedCount = 1;
        return selection;
    }
    /*! \brief One green 12 px circle on the northern shared vertex, gated as 2D's results row. */
    std::vector<MeshVertexMarkGroup> marks() const
    {
        MeshVertexMarkGroup group;
        MeshVertexMark mark;
        mark.scene = QPointF(kX0 + kSide, -(kY0 + kSide));
        mark.fill = pack(kGreen);
        mark.sizePx = 12.0f;
        mark.shape = int(OpenSWMM::Render::MarkerShape::Circle);
        group.marks.push_back(mark);
        group.sceneBox = QRectF(kX0, -(kY0 + kSide), 2.0 * kSide, kSide);
        group.triangles = 4;
        group.minCellAreaPx = 200.0;
        return {group};
    }

private slots:
    void initTestCase()
    {
        m_srs = std::make_unique<SpatialReferenceSystem>(QStringLiteral("EPSG"), 32632);
        m_frame = std::make_unique<GeoFrame>(m_srs.get());
        QVERIFY(m_frame->isGlobe());
    }

    void theGeometryFilesEachItemOnce()
    {
        const auto geometry = buildMeshDrapeGeometry(twoSquares(), *m_frame);
        QVERIFY(geometry);
        QCOMPARE(geometry->cellCount, 2);
        QCOMPARE(geometry->geomRevision, quint64(7));
        std::size_t triangles = 0;
        for (const std::vector<int> &bin : geometry->triangleBins)
            triangles += bin.size();
        std::size_t edges = 0;
        for (const std::vector<int> &bin : geometry->edgeBins)
            edges += bin.size();
        QCOMPARE(triangles, std::size_t(4));
        QCOMPARE(edges, std::size_t(7));
        // A meter in the plane: 1 / (111,319.49 m x cos(latitude)) degrees about the mesh.
        double lon = 0.0;
        double lat = 0.0;
        QVERIFY(m_frame->canvasToGeodetic(kX0 + kSide, kY0 + 0.5 * kSide, lon, lat));
        const double expected = 1.0 / (GeoFrame::kSemiMajor * kDegree * std::cos(lat * kDegree));
        QVERIFY2(std::abs(geometry->degreesPerSceneUnit / expected - 1.0) < 0.01,
                 qPrintable(
                     QStringLiteral("%1 vs %2").arg(geometry->degreesPerSceneUnit).arg(expected)));
        // Nothing to place, nothing to draw.
        MeshTopology empty;
        QVERIFY(!buildMeshDrapeGeometry(empty, *m_frame));
    }

    void theTilePaintsWhatTheCellPassDraws()
    {
        const auto geometry = buildMeshDrapeGeometry(twoSquares(), *m_frame);
        QVERIFY(geometry);
        const auto layer = drapeMesh(geometry, colors(), selection(), marks(), *m_frame);
        QVERIFY(layer && layer->render);
        QCOMPARE(layer->opacity, 1.0);
        // About 0.1 m a pixel: the mesh is 20 x 10 m across the tile's middle.
        const double half =
            12.8 * 1.0 / (GeoFrame::kSemiMajor * kDegree * std::cos(55.0 * kDegree));
        const TileBounds b = squareAround(*m_frame, kX0 + kSide, kY0 + 0.5 * kSide, half);
        const QImage image = layer->render(b, kSize);
        QVERIFY(!image.isNull());
        image.save(outputDir() + QStringLiteral("/two-squares.png"));
        const auto at = [&](double x, double y) {
            return image.pixelColor(pixelOf(*m_frame, b, x, y));
        };
        // Cell 0's color inside it, away from its sides.
        const QColor west = at(kX0 + 0.3 * kSide, kY0 + 0.6 * kSide);
        QVERIFY2(distance(west, kRed) <= 2, qPrintable(name(west)));
        // Cell 1 draws no color: the selection's fill alone.
        const QColor east = at(kX0 + 1.7 * kSide, kY0 + 0.4 * kSide);
        QVERIFY2(distance(east, MeshPass::kSelectionFill) <= 4, qPrintable(name(east)));
        // Cell 0's southern side: the edge's black.
        const QColor edge = at(kX0 + 0.5 * kSide, kY0);
        QVERIFY2(edge.red() < 60 && edge.green() < 60 && edge.blue() < 60 && edge.alpha() > 150,
                 qPrintable(name(edge)));
        // Cell 1's eastern side: the selection's outline over the edge.
        const QColor outline = at(kX0 + 2.0 * kSide, kY0 + 0.5 * kSide);
        QVERIFY2(distance(outline, MeshPass::kSelectionEdge) <= 40, qPrintable(name(outline)));
        // No outline inside cell 1 (its diagonal is shared by its two triangles).
        const QColor diagonal = at(kX0 + 1.5 * kSide, kY0 + 0.5 * kSide);
        QVERIFY2(distance(diagonal, MeshPass::kSelectionFill) <= 4, qPrintable(name(diagonal)));
        // The marker over everything at its vertex.
        const QColor marker = at(kX0 + kSide, kY0 + kSide);
        QVERIFY2(distance(marker, kGreen) <= 2, qPrintable(name(marker)));
        // Off the mesh, inside the tile (1.5 m west, 15 px off the western edge): nothing.
        QVERIFY(image.rect().contains(pixelOf(*m_frame, b, kX0 - 0.15 * kSide, kY0 + 0.5 * kSide)));
        QCOMPARE(at(kX0 - 0.15 * kSide, kY0 + 0.5 * kSide).alpha(), 0);
    }

    void shrinkingCellsLoseTheirEdgesAndMarkers()
    {
        const auto geometry = buildMeshDrapeGeometry(twoSquares(), *m_frame);
        QVERIFY(geometry);
        auto plain = colors();
        const auto layer = drapeMesh(geometry, plain, nullptr, marks(), *m_frame);
        QVERIFY(layer);
        // About 2.5 m a pixel: a cell is 4 px, its edges under the 6 px fade size half gone, the
        // markers below 2D's 200 px cell area.
        const double half = 320.0 / (GeoFrame::kSemiMajor * kDegree * std::cos(55.0 * kDegree));
        const TileBounds b = squareAround(*m_frame, kX0 + kSide, kY0 + 0.5 * kSide, half);
        const QImage image = layer->render(b, kSize);
        image.save(outputDir() + QStringLiteral("/two-squares-far.png"));
        int green = 0;
        int black = 0;
        int red = 0;
        for (int y = 0; y < kSize; ++y)
            for (int x = 0; x < kSize; ++x) {
                const QColor c = image.pixelColor(x, y);
                if (c.alpha() == 0)
                    continue;
                green += c.green() > 100 && c.red() < 60 ? 1 : 0;
                black += c.red() < 40 && c.green() < 40 && c.blue() < 40 && c.alpha() > 200 ? 1 : 0;
                red += c.red() > 200 && c.green() < 60 ? 1 : 0;
            }
        QVERIFY2(red > 0, "cell 0 is not drawn");
        QCOMPARE(green, 0);
        QCOMPARE(black, 0);
        // A tile well off the mesh paints nothing.
        const TileBounds away = squareAround(*m_frame, kX0 + 5000.0, kY0, half);
        const QImage empty = layer->render(away, kSize);
        QVERIFY(std::all_of(reinterpret_cast<const QRgb *>(empty.constBits()),
                            reinterpret_cast<const QRgb *>(empty.constBits()) + kSize * kSize,
                            [](QRgb p) { return qAlpha(p) == 0; }));
    }

    void eachEdgeKeepsItsOwnStroke()
    {
        const auto geometry = buildMeshDrapeGeometry(twoSquares(), *m_frame);
        QVERIFY(geometry);
        QCOMPARE(geometry->edges.size(), std::size_t(7));
        QCOMPARE(geometry->edges[0], (std::array<int, 2>{vid(0, 0), vid(1, 0)}));
        // C6b's per-edge strokes: cell 0's southern side blue, the others black.
        auto styled = colors();
        styled->edgeColors.assign(geometry->edges.size(), pack(QColor(0, 0, 0)));
        styled->edgeWidths.assign(geometry->edges.size(), 2.0f);
        styled->edgeColors[0] = pack(QColor(0, 0, 255));
        styled->edgeWidths[0] = 4.0f;
        const auto layer = drapeMesh(geometry, styled, nullptr, {}, *m_frame);
        QVERIFY(layer);
        const double half =
            12.8 * 1.0 / (GeoFrame::kSemiMajor * kDegree * std::cos(55.0 * kDegree));
        const TileBounds b = squareAround(*m_frame, kX0 + kSide, kY0 + 0.5 * kSide, half);
        const QImage image = layer->render(b, kSize);
        image.save(outputDir() + QStringLiteral("/two-squares-per-edge.png"));
        const QColor south = image.pixelColor(pixelOf(*m_frame, b, kX0 + 0.5 * kSide, kY0));
        QVERIFY2(south.blue() > 200 && south.red() < 60 && south.alpha() > 150,
                 qPrintable(name(south)));
        const QColor east = image.pixelColor(pixelOf(*m_frame, b, kX0 + 2.0 * kSide, kY0 + 5.0));
        QVERIFY2(east.blue() < 60 && east.alpha() > 150, qPrintable(name(east)));
    }

    void aTranslucentColorIsNeverDoubled()
    {
        const auto geometry = buildMeshDrapeGeometry(twoSquares(), *m_frame);
        QVERIFY(geometry);
        // Both cells half-transparent red, no edges: the sides the triangles share, and the
        // triangles that fall in one pixel far out, must keep the color's own alpha.
        auto glass = colors();
        glass->colors = {pack(QColor(255, 0, 0, 100)), pack(QColor(255, 0, 0, 100))};
        glass->edgeWidth = 0.0;
        const auto layer = drapeMesh(geometry, glass, nullptr, {}, *m_frame);
        QVERIFY(layer);
        const double meter = 1.0 / (GeoFrame::kSemiMajor * kDegree * std::cos(55.0 * kDegree));
        for (const double half : {12.8 * meter, 12800.0 * meter}) { // 0.1 and 100 m a pixel
            const TileBounds b = squareAround(*m_frame, kX0 + kSide, kY0 + 0.5 * kSide, half);
            const QImage image = layer->render(b, kSize);
            int drawn = 0;
            int maxAlpha = 0;
            for (int y = 0; y < kSize; ++y)
                for (int x = 0; x < kSize; ++x) {
                    const int alpha = image.pixelColor(x, y).alpha();
                    drawn += alpha > 0 ? 1 : 0;
                    maxAlpha = std::max(maxAlpha, alpha);
                }
            QVERIFY2(drawn > 0, qPrintable(QStringLiteral("nothing drawn at half %1").arg(half)));
            QVERIFY2(maxAlpha <= 101,
                     qPrintable(QStringLiteral("alpha %1 at half %2").arg(maxAlpha).arg(half)));
        }
    }

    void colorsOfOtherCellsDrawNothing()
    {
        const auto geometry = buildMeshDrapeGeometry(twoSquares(), *m_frame);
        auto other = colors();
        other->cellCount = 3;
        other->colors.push_back(0u);
        QVERIFY(!drapeMesh(geometry, other, nullptr, {}, *m_frame));
        QVERIFY(!drapeMesh(nullptr, colors(), nullptr, {}, *m_frame));
    }
};

QTEST_MAIN(TestSceneMeshDrape)
#include "test_scene_meshdrape.moc"
