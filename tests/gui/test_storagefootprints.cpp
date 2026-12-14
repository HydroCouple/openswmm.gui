/**
 * @file test_storagefootprints.cpp
 * @brief Storage unit footprints from [POLYGONS] (engine #262, the EPA SWMM 5.2.4 GUI layout) in
 *        the model layer, the scene-graph and painter map renderers, and a CRS reprojection.
 *
 * The fixture is the engine's own (tests/unit/engine/data/storage_polygons/epa524_layout.inp):
 * ST1 has a closed five-vertex footprint, ST2 the one-vertex row the 5.2.4 GUI writes for a
 * storage drawn without one, the storage S1 shares its name with the subcatchment whose rows
 * those are, and the J1 rows name no storage. A copy without ST1's rows, written by the test,
 * and the rendered painter images stay under tests/output/storage_footprints_2026-12-14/ for
 * review.
 */

#include "core/crsreproject.h"
#include "layers/swmmmodellayer.h"
#include "map/mapextent.h"
#include "map/spatialreferencesystem.h"
#include "map/swmmlayeritem.h"
#include "map/swmmlayerqsgrenderer.h"

#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_nodes.h>
#include <openswmm/engine/openswmm_spatial.h>

#include <ogr_spatialref.h>

#include <QDir>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <QSGGeometryNode>
#include <QSGTransformNode>
#include <QStyleOptionGraphicsItem>
#include <QTest>
#include <QTextStream>

#include <algorithm>
#include <cmath>
#include <memory>

namespace
{
/** @return The fixture folder (SWMMVIS_GUI_TEST_DATA or tests/gui/data). */
QDir dataDir()
{
    return QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral("tests/gui/data")));
}

/** @return The review folder for files this test writes (STORAGE_FOOTPRINTS_TEST_OUTPUT, set by
 *   CMake under tests/output); created on demand. */
QString outputDir()
{
    const QString dir = QStringLiteral(STORAGE_FOOTPRINTS_TEST_OUTPUT);
    QDir().mkpath(dir);
    return dir;
}

/** @return The EPA 5.2.4 layout fixture. */
QString fixture()
{
    return dataDir().filePath(QStringLiteral("storage_footprints/epa524_layout.inp"));
}

/** @return A copy of the fixture without ST1's [POLYGONS] rows, written for review. */
QString fixtureWithoutSt1()
{
    QFile in(fixture());
    if (!in.open(QIODevice::ReadOnly | QIODevice::Text))
        return {};
    const QString path = QDir(outputDir()).filePath(QStringLiteral("no_st1_footprint.inp"));
    QFile out(path);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate))
        return {};
    QTextStream read(&in);
    QTextStream write(&out);
    bool polygons = false;
    while (!read.atEnd()) {
        const QString line = read.readLine();
        if (line.startsWith(QLatin1Char('[')))
            polygons =
                line.trimmed().compare(QStringLiteral("[POLYGONS]"), Qt::CaseInsensitive) == 0;
        if (polygons && line.startsWith(QStringLiteral("ST1 ")))
            continue;
        write << line << '\n';
    }
    return path;
}

/** @return A loaded layer of @p path, or null. */
std::unique_ptr<SWMMModelLayer> load(const QString &path)
{
    auto layer = std::make_unique<SWMMModelLayer>(path);
    QList<QString> warnings, errors;
    if (!layer->loadModel(warnings, errors))
        return {};
    return layer;
}

/** @return The engine index of node @p name (the layer's node rows follow the engine's). */
int nodeIndex(const SWMMModelLayer &layer, const char *name)
{
    return swmm_node_index(layer.engine(), name);
}

/** ST1's footprint as the fixture writes it (closing vertex kept). */
const QVector<QPointF> kSt1{{200, 0}, {240, 0}, {250, 30}, {220, 50}, {200, 0}};

/** The map extent and widget size: one pixel per model unit, y down from the top (200). */
constexpr double kWidth = 400.0;
constexpr double kHeight = 200.0;

/** @return Model point @p p in the 400 x 200 widget's pixels. */
QPointF toPixel(const QPointF &p)
{
    return {p.x(), kHeight - p.y()};
}

/** ST1's area in px² (shoelace over its four distinct corners; one pixel per model unit). */
constexpr double kSt1Area = 1550.0;

/** Points inside ST1, in model units, at least 5 units from its edges and clear of its node
 *  glyph at (222.5, 18.75). */
const QVector<QPointF> kInsideSamples{{210, 10}, {240, 15}, {225, 40}};

/** @return True when pixel @p p lies in triangle @p a, @p b, @p c (either winding). */
bool inTriangle(const QPointF &p, const QPointF &a, const QPointF &b, const QPointF &c)
{
    const auto side = [](const QPointF &p0, const QPointF &p1, const QPointF &p2) {
        return (p1.x() - p0.x()) * (p2.y() - p0.y()) - (p1.y() - p0.y()) * (p2.x() - p0.x());
    };
    const double d1 = side(a, b, p), d2 = side(b, c, p), d3 = side(c, a, p);
    return !((d1 < 0 || d2 < 0 || d3 < 0) && (d1 > 0 || d2 > 0 || d3 > 0));
}

/** @brief Exposes the scene-graph build without a window. */
class Renderer : public SWMMLayerQSGRenderer
{
public:
    QSGNode *sync(QSGNode *old = nullptr) { return updatePaintNode(old, nullptr); }
};

/** What one geometry node paints over ST1. */
struct Cover {
    double area = 0.0;  ///< Total area of its triangles (in the color asked for), in px².
    int samplesHit = 0; ///< kInsideSamples covered by those triangles.
};

/**
 * @return For each triangle-list geometry node of the scene graph, the triangles' total area and
 *   the ST1 samples they cover, in pixels. A vertex-colored node counts only triangles whose three
 *   vertices carry @p colored (premultiplied); a flat-color node counts all its triangles when
 *   @p flat is true.
 */
QVector<Cover> covers(QSGNode *root, const QColor &colored, bool flat)
{
    QVector<Cover> found;
    const QMatrix4x4 toPx = static_cast<QSGTransformNode *>(root)->matrix();
    QVector<QSGNode *> pending{root};
    for (qsizetype n = 0; n < pending.size(); ++n) {
        for (auto *c = pending[n]->firstChild(); c; c = c->nextSibling())
            pending.append(c);
        if (pending[n]->type() != QSGNode::GeometryNodeType)
            continue;
        const QSGGeometry *g = static_cast<QSGGeometryNode *>(pending[n])->geometry();
        if (!g || g->drawingMode() != QSGGeometry::DrawTriangles)
            continue;
        const bool isColored = g->attributeCount() == 2;
        if (!isColored && !flat)
            continue;
        QVector<QPointF> px;
        for (int i = 0; i + 2 < g->vertexCount(); i += 3) {
            bool take = true;
            QPointF corner[3];
            for (int k = 0; k < 3; ++k) {
                if (isColored) {
                    const auto &v = g->vertexDataAsColoredPoint2D()[i + k];
                    take = take && v.r == colored.red() && v.g == colored.green() &&
                           v.b == colored.blue() && v.a == colored.alpha();
                    corner[k] = toPx.map(QPointF(v.x, v.y));
                } else {
                    const auto &v = g->vertexDataAsPoint2D()[i + k];
                    corner[k] = toPx.map(QPointF(v.x, v.y));
                }
            }
            if (take)
                px << corner[0] << corner[1] << corner[2];
        }
        Cover cover;
        for (int i = 0; i + 2 < px.size(); i += 3)
            cover.area += std::abs((px[i + 1].x() - px[i].x()) * (px[i + 2].y() - px[i].y()) -
                                   (px[i + 1].y() - px[i].y()) * (px[i + 2].x() - px[i].x())) *
                          0.5;
        for (const QPointF &s : kInsideSamples)
            for (int i = 0; i + 2 < px.size(); i += 3)
                if (inTriangle(toPixel(s), px[i], px[i + 1], px[i + 2])) {
                    ++cover.samplesHit;
                    break;
                }
        found << cover;
    }
    return found;
}

/** @return The number of geometry nodes that fill exactly ST1: every sample covered and an area
 *   of kSt1Area (within 0.01 px²). */
int st1Fills(const QVector<Cover> &found)
{
    return int(std::count_if(found.cbegin(), found.cend(), [](const Cover &c) {
        return c.samplesHit == kInsideSamples.size() && std::abs(c.area - kSt1Area) < 0.01;
    }));
}

/** Scene-graph nodes that fill ST1, by kind. */
struct Fills {
    int colored = 0; ///< Vertex-colored nodes, in the storage fill color.
    int flat = 0;    ///< Flat-color nodes (the selection overlays).
};

/**
 * @return The scene-graph renderer's ST1 fills for @p layer: ST1 selected before the first build,
 *   after it (the rebuild a selection change makes), and a forced full build into the first
 *   build's tree (as a larger pan or a zoom makes), as asked.
 */
Fills renderScene(SWMMModelLayer &layer, bool selectBeforeFirstBuild, bool selectAfterFirstBuild,
                  bool rebuildIntoTree = false)
{
    layer.setQsgRenderKinds(
        SWMMModelLayer::QsgKinds(SWMMModelLayer::QsgNodes | SWMMModelLayer::QsgLinks |
                                 SWMMModelLayer::QsgCatch | SWMMModelLayer::QsgGages));
    if (selectBeforeFirstBuild)
        layer.setSelectedElementNames({QStringLiteral("ST1")});
    Renderer renderer;
    renderer.setSize(QSizeF(kWidth, kHeight));
    renderer.setLayer(&layer);
    renderer.setMapExtent(MapExtent(0.0, 0.0, kWidth, kHeight));
    QSGNode *root = renderer.sync();
    if (selectAfterFirstBuild) {
        layer.setSelectedElementNames({QStringLiteral("ST1")});
        root = renderer.sync(root); // the rebuild a selection change makes
    }
    if (rebuildIntoTree) {
        renderer.forceRebuild();
        root = renderer.sync(root); // the full rebuild walks the existing children
    }
    Fills found;
    if (root) {
        found.colored = st1Fills(covers(root, layer.storageSymbol().fillColor, false));
        found.flat = st1Fills(covers(root, QColor(), true));
    }
    delete root;
    return found;
}

/** @return The painter path's image of @p layer, saved for review as @p name. */
QImage paint(SWMMModelLayer &layer, const QString &name)
{
    layer.setQsgRenderKinds(SWMMModelLayer::QsgKinds(SWMMModelLayer::QsgNone));
    SWMMLayerItem item(&layer);
    QImage image(int(kWidth), int(kHeight), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::white);
    QPainter painter(&image);
    // Scene space is (x, -y): model y = 0 lands on the bottom row.
    painter.translate(0.0, kHeight);
    QStyleOptionGraphicsItem option;
    option.exposedRect = QRectF(0.0, -kHeight, kWidth, kHeight);
    item.paint(&painter, &option, nullptr);
    painter.end();
    image.save(QDir(outputDir()).filePath(name));
    return image;
}

/** @brief Checks the storage fill is opaque at full kind and layer opacity, so its premultiplied
 *         vertex color and its painted pixels are the fill color itself. */
bool opaqueStorageFill(const SWMMModelLayer &layer)
{
    return layer.storageSymbol().fillColor.alpha() == 255 &&
           layer.categoryOpacity(SWMMModelLayer::CatStorage) == 1.0 && layer.opacity() == 1.0;
}

/** Inside ST1, clear of its node glyph (222.5, 18.75) and of the links: (235, 10). */
const QPoint kInsideSt1 = toPixel(QPointF(235.0, 10.0)).toPoint();
} // namespace

class TestStorageFootprints : public QObject
{
    Q_OBJECT

private slots:
    /**
     * @brief The layer keeps a storage unit's footprint as the engine read it, and only one of
     *        three or more vertices on a node that is a storage unit now.
     */
    void theLayerKeepsStorageFootprints()
    {
        auto layer = load(fixture());
        QVERIFY(layer);
        const int st1 = nodeIndex(*layer, "ST1");
        QVERIFY(st1 >= 0);
        QCOMPARE(layer->storageFootprint(st1), kSt1);
        // EPA's one-vertex row is no footprint (Umap.pas draws none below three vertices).
        QVERIFY(layer->storageFootprint(nodeIndex(*layer, "ST2")).isEmpty());
        // The storage S1's name belongs to the subcatchment S1, which takes the rows.
        QVERIFY(layer->storageFootprint(nodeIndex(*layer, "S1")).isEmpty());
        QVERIFY(layer->storageFootprint(nodeIndex(*layer, "J1")).isEmpty());
        QVERIFY(layer->storageFootprint(-1).isEmpty());
        QVERIFY(layer->storageFootprint(99).isEmpty());

        // A storage converted to a junction shows none; the engine keeps it, so converting back
        // shows it again.
        QString error;
        QVERIFY2(layer->applyNodeConvert(QStringLiteral("ST1"), SWMM_NODE_JUNCTION, nullptr,
                                         nullptr, &error),
                 qPrintable(error));
        QVERIFY(layer->storageFootprint(st1).isEmpty());
        QVERIFY2(layer->applyNodeConvert(QStringLiteral("ST1"), SWMM_NODE_STORAGE, nullptr, nullptr,
                                         &error),
                 qPrintable(error));
        QCOMPARE(layer->storageFootprint(st1), kSt1);
    }

    /** @brief The scene-graph map fills ST1's footprint in the storage fill color. */
    void theSceneGraphMapFillsTheFootprint()
    {
        auto layer = load(fixture());
        QVERIFY(layer);
        QVERIFY(opaqueStorageFill(*layer));
        // One node's triangles in the storage fill cover ST1 and add up to its area.
        const Fills drawn = renderScene(*layer, false, false);
        QCOMPARE(drawn.colored, 1);
        QCOMPARE(drawn.flat, 0); // nothing selected

        auto without = load(fixtureWithoutSt1());
        QVERIFY(without);
        QCOMPARE(renderScene(*without, false, false).colored, 0);
    }

    /** @brief A selected storage unit's footprint takes the polygon selection fill. */
    void theSceneGraphMapHighlightsASelectedFootprint()
    {
        auto first = load(fixture());
        QVERIFY(first);
        QCOMPARE(renderScene(*first, true, false).flat, 1); // selected before the full build
        auto later = load(fixture());
        QVERIFY(later);
        QCOMPARE(renderScene(*later, false, true).flat, 1); // selected after the first build
    }

    /** @brief A full rebuild into the existing scene graph (a larger pan, a zoom) keeps the
     *         footprint and its selection where they were. */
    void theSceneGraphMapKeepsTheFootprintThroughARebuild()
    {
        auto layer = load(fixture());
        QVERIFY(layer);
        QVERIFY(opaqueStorageFill(*layer));
        const Fills drawn = renderScene(*layer, true, false, true);
        QCOMPARE(drawn.colored, 1);
        QCOMPARE(drawn.flat, 1);
    }

    /** @brief The painter map (scene graph off) fills ST1's footprint too. */
    void thePainterMapFillsTheFootprint()
    {
        auto layer = load(fixture());
        QVERIFY(layer);
        QVERIFY(opaqueStorageFill(*layer));
        const QColor fill = layer->storageSymbol().fillColor;
        const QImage drawn = paint(*layer, QStringLiteral("painter_st1.png"));
        QCOMPARE(drawn.pixelColor(kInsideSt1).rgb(), fill.rgb());

        auto without = load(fixtureWithoutSt1());
        QVERIFY(without);
        const QImage bare = paint(*without, QStringLiteral("painter_no_st1.png"));
        QCOMPARE(bare.pixelColor(kInsideSt1).rgb(), QColor(Qt::white).rgb());
    }

    /** @brief A CRS change moves the footprint as OGR moves its vertices. */
    void reprojectionMovesTheFootprint()
    {
        auto layer = load(fixture());
        QVERIFY(layer);
        SWMM_Engine engine = layer->engine();
        const int st1 = nodeIndex(*layer, "ST1");
        const SpatialReferenceSystem from(QStringLiteral("EPSG"), 32617);
        const SpatialReferenceSystem to(QStringLiteral("EPSG"), 32618);

        OGRSpatialReference a;
        OGRSpatialReference b;
        QCOMPARE(a.importFromEPSG(32617), OGRERR_NONE);
        QCOMPARE(b.importFromEPSG(32618), OGRERR_NONE);
        a.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        b.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        std::unique_ptr<OGRCoordinateTransformation> ct(OGRCreateCoordinateTransformation(&a, &b));
        QVERIFY(ct);
        std::vector<double> ex, ey;
        for (const QPointF &p : kSt1) {
            ex.push_back(p.x());
            ey.push_back(p.y());
        }
        QVERIFY(ct->Transform(int(ex.size()), ex.data(), ey.data()));

        QString error;
        QVERIFY2(CRSReproject::reprojectModel(engine, from, to, nullptr, &error),
                 qPrintable(error));
        int count = 0;
        QCOMPARE(swmm_spatial_get_storage_polygon_count(engine, st1, &count), 0);
        QCOMPARE(count, int(kSt1.size()));
        std::vector<double> x(static_cast<std::size_t>(count)), y(static_cast<std::size_t>(count));
        QCOMPARE(swmm_spatial_get_storage_polygon(engine, st1, x.data(), y.data(), count), 0);
        for (int i = 0; i < count; ++i) {
            QVERIFY2(std::abs(x[std::size_t(i)] - ex[std::size_t(i)]) < 1e-6 &&
                         std::abs(y[std::size_t(i)] - ey[std::size_t(i)]) < 1e-6,
                     qPrintable(QStringLiteral("vertex %1: (%2, %3), expected (%4, %5)")
                                    .arg(i)
                                    .arg(x[std::size_t(i)], 0, 'f', 6)
                                    .arg(y[std::size_t(i)], 0, 'f', 6)
                                    .arg(ex[std::size_t(i)], 0, 'f', 6)
                                    .arg(ey[std::size_t(i)], 0, 'f', 6)));
        }
    }
};

QTEST_MAIN(TestStorageFootprints)
#include "test_storagefootprints.moc"
