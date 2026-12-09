/**
 * @file      test_scene_meshdrape.cpp
 * @brief     Mesh drape (owner 2026-12-09, workplans/3D_GLOBE_VIEWER_VIEW_TAB_AND_DATUM_2026-12-09.md,
 *            section "Mesh drape"): the 2D mesh painted onto the globe's imagery tiles.
 * @details   Two 10 m squares side by side, two triangles each, in EPSG:32632. A tile around them
 *            is rendered the way BasemapTileSource composes a drawn layer, and its pixels must show
 *            what the 3D cell pass shows: the cell colors, the edges, the selection's fill and
 *            outline; edges fade when the cells shrink; a tile off the mesh is empty. The vertex
 *            markers are not painted (they stay 3D). Phase D (owner 2026-12-09, "Paint into
 *            drape"): the displays 2D draws per pixel (smooth fills, filled contours, contour
 *            lines) are shaded pixel by pixel over the cells, under the selection and the edges.
 *            Images go to tests/output/globe3d/mesh-drape.
 * @author    Caleb Buahin
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "map/spatialreferencesystem.h"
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

/*! \brief Canvas point (x, y) in a tile rendered over \p b, in pixels (a pixel's center at
 *  its index + 0.5). */
QPointF pointOf(const GeoFrame &frame, const TileBounds &b, double x, double y)
{
    double lon = 0.0;
    double lat = 0.0;
    frame.canvasToGeodetic(x, y, lon, lat);
    const auto mercator = [](double latDeg) { return std::asinh(std::tan(latDeg * kDegree)); };
    const double px = (lon - b.west) / (b.east - b.west) * kSize;
    const double py =
        (mercator(b.north) - mercator(lat)) / (mercator(b.north) - mercator(b.south)) * kSize;
    return QPointF(px, py);
}

/*! \brief The pixel of canvas point (x, y) in a tile rendered over \p b. */
QPoint pixelOf(const GeoFrame &frame, const TileBounds &b, double x, double y)
{
    const QPointF p = pointOf(frame, b, x, y);
    return QPoint(int(std::floor(p.x())), int(std::floor(p.y())));
}

/*! \brief The premultiplied pixel at \p p (the drape's own format). */
QRgb rawPixel(const QImage &image, const QPoint &p)
{
    return reinterpret_cast<const QRgb *>(image.constScanLine(p.y()))[p.x()];
}

/*! \brief Premultiplied \p top over \p under. */
QRgb overPremultiplied(QRgb top, QRgb under)
{
    QRgb out = 0;
    for (int shift : {0, 8, 16, 24}) {
        const int t = int((top >> shift) & 0xffu);
        const int u = int((under >> shift) & 0xffu);
        out |= QRgb(t + (u * (255 - qAlpha(top)) + 127) / 255) << shift;
    }
    return out;
}

/*! \brief The largest difference between two premultiplied pixels' channels. */
int rgbDistance(QRgb a, QRgb b)
{
    return std::max({std::abs(qRed(a) - qRed(b)), std::abs(qGreen(a) - qGreen(b)),
                     std::abs(qBlue(a) - qBlue(b)), std::abs(qAlpha(a) - qAlpha(b))});
}

QString rgbName(QRgb c)
{
    return QStringLiteral("#%1").arg(c, 8, 16, QLatin1Char('0'));
}

/*! \brief A field layer of \p kind that paints every triangle of the two squares with one
 *  premultiplied color. */
MeshFieldLayer flatField(QRgb color)
{
    MeshFieldLayer layer;
    layer.kind = MeshFieldLayer::Kind::Colors;
    layer.colors.assign(4, {color, color, color});
    return layer;
}

std::shared_ptr<MeshFieldsSnapshot> fieldsOf(std::vector<MeshFieldLayer> layers)
{
    auto fields = std::make_shared<MeshFieldsSnapshot>();
    fields->layers = std::move(layers);
    fields->triangles = 4;
    return fields;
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
    /*! \brief About 0.1 m a pixel: the mesh is 20 x 10 m across the tile's middle. */
    TileBounds nearTile() const
    {
        const double half =
            12.8 * 1.0 / (GeoFrame::kSemiMajor * kDegree * std::cos(55.0 * kDegree));
        return squareAround(*m_frame, kX0 + kSide, kY0 + 0.5 * kSide, half);
    }
    /*! \brief Pixel of the point \p east, \p north meters from the mesh's southwest corner. */
    QPoint pixelAt(const TileBounds &b, double east, double north) const
    {
        return pixelOf(*m_frame, b, kX0 + east, kY0 + north);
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
        // Nothing to place, nothing to draw.
        MeshTopology empty;
        QVERIFY(!buildMeshDrapeGeometry(empty, *m_frame));
    }

    void theTilePaintsWhatTheCellPassDraws()
    {
        const auto geometry = buildMeshDrapeGeometry(twoSquares(), *m_frame);
        QVERIFY(geometry);
        const auto layer = drapeMesh(geometry, colors(), selection());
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
        // Off the mesh, inside the tile (1.5 m west, 15 px off the western edge): nothing.
        QVERIFY(image.rect().contains(pixelOf(*m_frame, b, kX0 - 0.15 * kSide, kY0 + 0.5 * kSide)));
        QCOMPARE(at(kX0 - 0.15 * kSide, kY0 + 0.5 * kSide).alpha(), 0);
    }

    void shrinkingCellsLoseTheirEdges()
    {
        const auto geometry = buildMeshDrapeGeometry(twoSquares(), *m_frame);
        QVERIFY(geometry);
        auto plain = colors();
        const auto layer = drapeMesh(geometry, plain, nullptr);
        QVERIFY(layer);
        // About 2.5 m a pixel: a cell is 4 px, its edges under the 6 px fade size half gone.
        const double half = 320.0 / (GeoFrame::kSemiMajor * kDegree * std::cos(55.0 * kDegree));
        const TileBounds b = squareAround(*m_frame, kX0 + kSide, kY0 + 0.5 * kSide, half);
        const QImage image = layer->render(b, kSize);
        image.save(outputDir() + QStringLiteral("/two-squares-far.png"));
        int black = 0;
        int red = 0;
        for (int y = 0; y < kSize; ++y)
            for (int x = 0; x < kSize; ++x) {
                const QColor c = image.pixelColor(x, y);
                if (c.alpha() == 0)
                    continue;
                black += c.red() < 40 && c.green() < 40 && c.blue() < 40 && c.alpha() > 200 ? 1 : 0;
                red += c.red() > 200 && c.green() < 60 ? 1 : 0;
            }
        QVERIFY2(red > 0, "cell 0 is not drawn");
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
        const auto layer = drapeMesh(geometry, styled, nullptr);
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
        const auto layer = drapeMesh(geometry, glass, nullptr);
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

    void fieldsArePaintedOverTheCells()
    {
        // Phase D (owner 2026-12-09, "Paint into drape"): a display 2D draws per pixel is shaded
        // pixel by pixel over the cells, each pixel shadeMeshField() at its center in its
        // triangle (the corners in the triangle's order).
        const auto geometry = buildMeshDrapeGeometry(twoSquares(), *m_frame);
        QVERIFY(geometry);
        auto plain = colors();
        plain->edgeWidth = 0.0;
        // Cell 0: opaque corners blended across each triangle; cell 1: a half-transparent green
        // over no color.
        const QRgb glass = qPremultiply(qRgba(0, 255, 0, 128));
        MeshFieldLayer smooth = flatField(glass);
        smooth.colors[0] = {0xff0000ffu, 0xffff0000u, 0xff00ff00u};
        smooth.colors[1] = {0xff0000ffu, 0xff00ff00u, 0xffffffffu};
        const auto layer = drapeMesh(geometry, plain, nullptr, fieldsOf({smooth}));
        QVERIFY(layer);
        const TileBounds b = nearTile();
        const QImage image = layer->render(b, kSize);
        image.save(outputDir() + QStringLiteral("/fields-colors.png"));
        // Triangle 0 is cell 0's southeast half: corners (0, 0), (10, 0), (10, 10) m.
        const std::array<QPointF, 3> corners = {pointOf(*m_frame, b, kX0, kY0),
                                                pointOf(*m_frame, b, kX0 + kSide, kY0),
                                                pointOf(*m_frame, b, kX0 + kSide, kY0 + kSide)};
        for (const QPointF &m : {QPointF(7.0, 2.0), QPointF(5.0, 3.0), QPointF(9.0, 6.0)}) {
            const QPoint p = pixelAt(b, m.x(), m.y());
            const QRgb want = shadeMeshField(smooth, 0, corners, QPointF(p) + QPointF(0.5, 0.5));
            const QRgb got = rawPixel(image, p);
            QVERIFY2(rgbDistance(got, want) <= 1,
                     qPrintable(QStringLiteral("at %1, %2 m: %3, the shade is %4")
                                    .arg(m.x())
                                    .arg(m.y())
                                    .arg(rgbName(got), rgbName(want))));
        }
        // The shade varies across the triangle (not one color per triangle).
        QVERIFY(rgbDistance(rawPixel(image, pixelAt(b, 9.0, 1.0)),
                            rawPixel(image, pixelAt(b, 9.0, 8.0))) > 100);
        // Cell 1: the glass over no color.
        const QRgb east = rawPixel(image, pixelAt(b, 15.0, 4.0));
        QVERIFY2(rgbDistance(east, glass) <= 1, qPrintable(rgbName(east)));
    }

    void fieldsLieUnderTheSelectionAndTheEdges()
    {
        // The cell pass's order: the cells, the fields, then the selection's fill, the edges and
        // the selected cells' outline.
        const auto geometry = buildMeshDrapeGeometry(twoSquares(), *m_frame);
        QVERIFY(geometry);
        const QRgb blue = 0xff0000ffu;
        const auto layer = drapeMesh(geometry, colors(), selection(), fieldsOf({flatField(blue)}));
        QVERIFY(layer);
        const TileBounds b = nearTile();
        const QImage image = layer->render(b, kSize);
        image.save(outputDir() + QStringLiteral("/fields-selection-edges.png"));
        const QRgb west = rawPixel(image, pixelAt(b, 3.0, 6.0));
        QVERIFY2(rgbDistance(west, blue) <= 1, qPrintable(rgbName(west)));
        // Cell 1 is selected: the selection's fill over the field.
        const QRgb fill = overPremultiplied(qPremultiply(MeshPass::kSelectionFill.rgba()), blue);
        const QRgb east = rawPixel(image, pixelAt(b, 17.0, 4.0));
        QVERIFY2(rgbDistance(east, fill) <= 2,
                 qPrintable(QStringLiteral("%1, want %2").arg(rgbName(east), rgbName(fill))));
        // Cell 0's southern side: the edge's black over the field.
        const QRgb edge = rawPixel(image, pixelAt(b, 5.0, 0.0));
        QVERIFY2(qRed(edge) < 60 && qGreen(edge) < 60 && qBlue(edge) < 60 && qAlpha(edge) > 150,
                 qPrintable(rgbName(edge)));
        // Cell 1's eastern side: the selection's outline.
        const QColor outline = image.pixelColor(pixelAt(b, 20.0, 5.0));
        QVERIFY2(distance(outline, MeshPass::kSelectionEdge) <= 40, qPrintable(name(outline)));
    }

    void isolinesLieAtTheirLevels()
    {
        // Contour lines: the value rises 1 a meter eastward; lines at 5 and 15, 1 px each way.
        const auto geometry = buildMeshDrapeGeometry(twoSquares(), *m_frame);
        QVERIFY(geometry);
        auto plain = colors();
        plain->edgeWidth = 0.0;
        MeshFieldLayer lines;
        lines.kind = MeshFieldLayer::Kind::Isolines;
        const auto east = [&](int v) { return float(v % 3) * float(kSide); }; // vid(i, j) = 3j + i
        for (const std::array<int, 3> &tri : twoSquares().triangles)
            lines.values.push_back({east(tri[0]), east(tri[1]), east(tri[2])});
        lines.levels = {5.0, 15.0};
        lines.levelColors = {0xffffffffu};
        lines.halfWidths = {1.0f, 1.0f};
        const auto layer = drapeMesh(geometry, plain, nullptr, fieldsOf({lines}));
        QVERIFY(layer);
        const TileBounds b = nearTile();
        const QImage image = layer->render(b, kSize);
        image.save(outputDir() + QStringLiteral("/fields-isolines.png"));
        for (const double north : {2.0, 7.0}) { // both of cell 0's triangles
            const QRgb on = rawPixel(image, pixelAt(b, 5.0, north));
            QVERIFY2(rgbDistance(on, 0xffffffffu) <= 1, qPrintable(rgbName(on)));
        }
        const QRgb off = rawPixel(image, pixelAt(b, 3.0, 5.0));
        QVERIFY2(rgbDistance(off, 0xffff0000u) <= 1, qPrintable(rgbName(off)));
        const QRgb overNothing = rawPixel(image, pixelAt(b, 15.0, 5.0));
        QVERIFY2(rgbDistance(overNothing, 0xffffffffu) <= 1, qPrintable(rgbName(overNothing)));
        QCOMPARE(qAlpha(rawPixel(image, pixelAt(b, 12.0, 5.0))), 0);
    }

    void fieldLayersComposeBottomUp()
    {
        // 2D's paint order: each display over the ones under it.
        const auto geometry = buildMeshDrapeGeometry(twoSquares(), *m_frame);
        QVERIFY(geometry);
        const QRgb blue = 0xff0000ffu;
        const QRgb glass = qPremultiply(qRgba(0, 255, 0, 128));
        auto plain = colors();
        plain->edgeWidth = 0.0;
        const auto layer =
            drapeMesh(geometry, plain, nullptr, fieldsOf({flatField(blue), flatField(glass)}));
        QVERIFY(layer);
        const QImage image = layer->render(nearTile(), kSize);
        const QRgb got = rawPixel(image, pixelAt(nearTile(), 3.0, 6.0));
        const QRgb want = overPremultiplied(glass, blue);
        QVERIFY2(rgbDistance(got, want) <= 2,
                 qPrintable(QStringLiteral("%1, want %2").arg(rgbName(got), rgbName(want))));
    }

    void aTranslucentFieldIsNeverDoubled()
    {
        // As the cells: a side two triangles share, and the triangles that fall in one pixel far
        // out, keep the field's own alpha.
        const auto geometry = buildMeshDrapeGeometry(twoSquares(), *m_frame);
        QVERIFY(geometry);
        auto bare = colors();
        bare->colors = {0u, 0u};
        bare->edgeWidth = 0.0;
        const auto layer = drapeMesh(geometry, bare, nullptr,
                                     fieldsOf({flatField(qPremultiply(qRgba(255, 0, 0, 100)))}));
        QVERIFY(layer);
        const double meter = 1.0 / (GeoFrame::kSemiMajor * kDegree * std::cos(55.0 * kDegree));
        for (const double half : {12.8 * meter, 12800.0 * meter}) { // 0.1 and 100 m a pixel
            const TileBounds b = squareAround(*m_frame, kX0 + kSide, kY0 + 0.5 * kSide, half);
            const QImage image = layer->render(b, kSize);
            int drawn = 0;
            int maxAlpha = 0;
            for (int y = 0; y < kSize; ++y)
                for (int x = 0; x < kSize; ++x) {
                    const int alpha = qAlpha(rawPixel(image, QPoint(x, y)));
                    drawn += alpha > 0 ? 1 : 0;
                    maxAlpha = std::max(maxAlpha, alpha);
                }
            QVERIFY2(drawn > 0, qPrintable(QStringLiteral("nothing drawn at half %1").arg(half)));
            QVERIFY2(maxAlpha <= 101,
                     qPrintable(QStringLiteral("alpha %1 at half %2").arg(maxAlpha).arg(half)));
        }
    }

    void fieldsOfOtherTrianglesDrawNothing()
    {
        const auto geometry = buildMeshDrapeGeometry(twoSquares(), *m_frame);
        QVERIFY(geometry);
        auto fields = fieldsOf({flatField(0xff0000ffu)});
        fields->triangles = 3;
        const auto layer = drapeMesh(geometry, colors(), nullptr, fields);
        QVERIFY2(layer, "the cells are drawn without the fields");
        const QImage image = layer->render(nearTile(), kSize);
        const QRgb west = rawPixel(image, pixelAt(nearTile(), 3.0, 6.0));
        QVERIFY2(rgbDistance(west, 0xffff0000u) <= 1, qPrintable(rgbName(west)));
    }

    void colorsOfOtherCellsDrawNothing()
    {
        const auto geometry = buildMeshDrapeGeometry(twoSquares(), *m_frame);
        auto other = colors();
        other->cellCount = 3;
        other->colors.push_back(0u);
        QVERIFY(!drapeMesh(geometry, other, nullptr));
        QVERIFY(!drapeMesh(nullptr, colors(), nullptr));
    }
};

QTEST_MAIN(TestSceneMeshDrape)
#include "test_scene_meshdrape.moc"
