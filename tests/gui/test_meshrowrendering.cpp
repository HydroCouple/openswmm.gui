/**
 * @file      test_meshrowrendering.cpp
 * @brief     Mesh style rows, Phase 4 (workplans/MESH_STYLE_ROWS_2026-12-03.md): the QSG renderer
 *            draws every cell / edge / vertex row through its own node group and cache, in the
 *            layer's row order; cell rows contour bed elevation or any numeric attribute; edge
 *            and vertex rows color and size by an attribute; removed rows lose their nodes; the
 *            LOD intents follow any visible row; the CPU fallback honors the same toggles.
 *            Reviewable output lands in tests/gui/data/output_meshrowrendering/.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "layers/swmm2dmeshlayer.h"
#include "map/mapextent.h"
#include "map/swmm2dmeshqsgrenderer.h"
#include "mesh/meshresult.h"
#include "render/classificationscheme.h"
#include "render/sublayers/contourbandsublayer.h"
#include "render/sublayers/isolinesublayer.h"
#include "render/sublayers/meshbcsublayer.h"
#include "render/sublayers/meshedgesublayer.h"
#include "render/sublayers/meshfillsublayer.h"
#include "render/sublayers/meshnodesublayer.h"

#include <QDir>
#include <QFile>
#include <QGraphicsScene>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QSGFlatColorMaterial>
#include <QSGGeometryNode>
#include <QSGTransformNode>
#include <QVector3D>
#include <QtTest>

#include <cmath>
#include <memory>

using namespace OpenSWMM::Render;

namespace
{

QString outputDir()
{
    QString dir = qEnvironmentVariable("SWMMVIS_MESH_ROW_RENDERING_OUTPUT");
    if (dir.isEmpty())
        dir = QDir::current().filePath(QStringLiteral("output_meshrowrendering"));
    QDir().mkpath(dir);
    return dir;
}

void writeJson(const QString &name, const QJsonObject &obj)
{
    QFile f(QDir(outputDir()).filePath(name));
    QVERIFY2(f.open(QIODevice::WriteOnly | QIODevice::Truncate), qPrintable(f.errorString()));
    f.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
}

/** @brief Four flat-ish triangles over 0..2 × 0..1 (z = 5 + x) with Manning's n 0.01, 0.02,
 *  0.03, 0.10; the left pair tagged LAWN, the right pair PAD; vertices 0 and 3 tagged A, vertex
 *  5 tagged B. Nine unique edges: six on the boundary, three interior. */
mesh::MeshResult stripMesh()
{
    mesh::MeshResult mesh;
    for (const QPointF &p : {QPointF(0, 0), QPointF(1, 0), QPointF(2, 0), QPointF(0, 1),
                             QPointF(1, 1), QPointF(2, 1)}) {
        mesh::MeshVertex v;
        v.xy = p;
        v.z = 5.0 + p.x();
        mesh.vertices.append(v);
    }
    mesh.vertices[0].tag = QStringLiteral("A");
    mesh.vertices[3].tag = QStringLiteral("A");
    mesh.vertices[5].tag = QStringLiteral("B");
    const int tris[4][3] = {{0, 1, 4}, {0, 4, 3}, {1, 2, 5}, {1, 5, 4}};
    const double n[4] = {.01, .02, .03, .10};
    for (int i = 0; i < 4; ++i) {
        mesh::MeshTriangle t;
        t.v0 = tris[i][0];
        t.v1 = tris[i][1];
        t.v2 = tris[i][2];
        t.mannings = n[i];
        t.tag = i < 2 ? QStringLiteral("LAWN") : QStringLiteral("PAD");
        mesh.triangles.append(t);
    }
    mesh.ok = true;
    return mesh;
}

/** @brief Active mesh with every zoom gate open, the hillshade flat and only \p shown visible. */
void prepare(SWMM2DMeshLayer &layer, std::initializer_list<ISublayer *> shown)
{
    layer.setActiveMesh(true);
    layer.setEdgeZoomMinCellPx(0);
    layer.setVertexZoomMinCellPx(0);
    for (auto *sub : layer.sublayers())
        sub->setVisible(false);
    for (auto *sub : shown)
        sub->setVisible(true);
    for (auto *row : layer.cellRows())
        row->fillStyle()->setHillshadeStrength(0);
    layer.meshEdgeSublayer()->edgeStyle()->setUseSlopeDrivenWidth(false);
}

class MeshRenderer : public SWMM2DMeshQSGRenderer
{
public:
    QSGNode *sync(QSGNode *old = nullptr) { return updatePaintNode(old, nullptr); }
};

/** @brief A 330 x 180 px renderer over the strip: the extent's 11:6 aspect, so the scale is
 *  uniform (150 px per unit) and quad widths measure the same in every direction. */
std::unique_ptr<MeshRenderer> attach(SWMM2DMeshLayer &layer)
{
    auto r = std::make_unique<MeshRenderer>();
    r->setWidth(330);
    r->setHeight(180);
    r->setLayer(&layer);
    r->setMapExtent(MapExtent(-.1, -.1, 2.1, 1.1));
    return r;
}

// Root child order (SceneNodes): cellsUnder(0), edgeRows(1), edgeWall(2), edgeBc(3..8),
// cellsOver(9), vertexRows(10), coupledMark(11), ..., cellLabels(18).
constexpr int kCellsUnder = 0;
constexpr int kEdgeRows = 1;
constexpr int kCellsOver = 9;
constexpr int kVertexRows = 10;
constexpr int kCellLabels = 18;

QSGNode *childAt(QSGNode *parent, int index)
{
    QSGNode *node = parent ? parent->firstChild() : nullptr;
    while (node && index-- > 0)
        node = node->nextSibling();
    return node;
}
int childCount(QSGNode *parent)
{
    int n = 0;
    for (QSGNode *c = parent ? parent->firstChild() : nullptr; c; c = c->nextSibling())
        ++n;
    return n;
}
QSGGeometryNode *geometryAt(QSGNode *parent, int index)
{
    QSGNode *node = childAt(parent, index);
    return node && node->type() == QSGNode::GeometryNodeType ? static_cast<QSGGeometryNode *>(node)
                                                             : nullptr;
}
/** @return A row group's child geometry: container → row group → child. */
QSGGeometryNode *rowPass(QSGNode *root, int container, int row, int child)
{
    return geometryAt(childAt(childAt(root, container), row), child);
}
int vertexCount(QSGGeometryNode *g)
{
    return g ? g->geometry()->vertexCount() : -1;
}
/** @return The distinct opaque colors of a per-vertex-colored node. */
QSet<QRgb> colorsOf(QSGGeometryNode *g)
{
    QSet<QRgb> out;
    if (!g || g->geometry()->attributeCount() != 2)
        return out;
    const auto *v = g->geometry()->vertexDataAsColoredPoint2D();
    for (int i = 0; i < g->geometry()->vertexCount(); ++i)
        out.insert(qRgb(v[i].r, v[i].g, v[i].b));
    return out;
}
QByteArray colorBytes(QSGGeometryNode *g)
{
    QByteArray out;
    if (!g)
        return out;
    const auto *v = g->geometry()->vertexDataAsColoredPoint2D();
    for (int i = 0; i < g->geometry()->vertexCount(); ++i)
        out.append(char(v[i].r)).append(char(v[i].g)).append(char(v[i].b)).append(char(v[i].a));
    return out;
}
/** @return Screen widths in px of the thick-segment quads of a colored node (one per six
 *  vertices: |v0 - v2| is the quad's cross dimension). */
QVector<double> quadWidthsPx(QSGTransformNode *root, QSGGeometryNode *g)
{
    QVector<double> out;
    if (!g)
        return out;
    const auto *v = g->geometry()->vertexDataAsColoredPoint2D();
    for (int i = 0; i + 2 < g->geometry()->vertexCount(); i += 6)
        out << root->matrix()
                   .mapVector(QVector3D(v[i].x - v[i + 2].x, v[i].y - v[i + 2].y, 0))
                   .length();
    return out;
}
/** @return Screen extents in px of each square marker (six vertices per marker). */
QVector<double> markerExtentsPx(QSGTransformNode *root, QSGGeometryNode *g)
{
    QVector<double> out;
    if (!g)
        return out;
    const auto *v = g->geometry()->vertexDataAsColoredPoint2D();
    for (int i = 0; i + 5 < g->geometry()->vertexCount(); i += 6) {
        float minX = v[i].x, maxX = v[i].x;
        for (int k = 1; k < 6; ++k) {
            minX = std::min(minX, v[i + k].x);
            maxX = std::max(maxX, v[i + k].x);
        }
        out << root->matrix().mapVector(QVector3D(maxX - minX, 0, 0)).length();
    }
    return out;
}

QImage paintFallback(SWMM2DMeshLayer &layer)
{
    QGraphicsScene scene;
    layer.populateScene(&scene, layer.extent(), nullptr);
    QImage image(360, 180, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::white);
    QPainter painter(&image);
    scene.render(&painter, QRectF(0, 0, 360, 180), QRectF(-.1, -.1, 2.2, 1.2));
    painter.end();
    layer.depopulateScene(&scene);
    return image;
}
int paintedPixels(const QImage &image)
{
    int n = 0;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            if (image.pixelColor(x, y) != QColor(Qt::white))
                ++n;
    return n;
}

} // namespace

class TestMeshRowRendering : public QObject
{
    Q_OBJECT

private slots:
    /** @brief Two cell rows draw into two groups under the wireframe in sublayers() order,
     *  with their own colors and caches; moving a row reorders the groups. */
    void twoCellRows_paintInOrderAndIndependentCaches()
    {
        SWMM2DMeshLayer layer(stripMesh(), QStringLiteral("two_rows.2dm"));
        auto *mannings = layer.addCellSublayer("mannings");
        QVERIFY(mannings);
        prepare(layer, {layer.meshFillSublayer(), mannings});
        auto renderer = attach(layer);
        std::unique_ptr<QSGTransformNode> root(static_cast<QSGTransformNode *>(renderer->sync()));
        QVERIFY(root);
        QSGNode *under = childAt(root.get(), kCellsUnder);
        QCOMPARE(childCount(under), 2);
        QCOMPARE(childCount(childAt(root.get(), kCellsOver)), 2);
        QCOMPARE(childCount(childAt(root.get(), kCellLabels)), 2);
        QCOMPARE(vertexCount(rowPass(root.get(), kCellsUnder, 0, 0)), 12);
        QCOMPARE(vertexCount(rowPass(root.get(), kCellsUnder, 1, 0)), 12);
        // Bed elevation (Terrain ramp) and Manning's n (Viridis) color differently.
        QVERIFY(colorsOf(rowPass(root.get(), kCellsUnder, 0, 0)) !=
                colorsOf(rowPass(root.get(), kCellsUnder, 1, 0)));
        const QByteArray fillBefore = colorBytes(rowPass(root.get(), kCellsUnder, 0, 0));
        const QByteArray manningsBefore = colorBytes(rowPass(root.get(), kCellsUnder, 1, 0));

        // A style edit on one row recolors only that row (independent caches).
        auto scheme = mannings->fillStyle()->scheme();
        scheme.setRampName(QStringLiteral("Plasma"));
        mannings->fillStyle()->setScheme(scheme);
        root.reset(static_cast<QSGTransformNode *>(renderer->sync(root.release())));
        QCOMPARE(colorBytes(rowPass(root.get(), kCellsUnder, 0, 0)), fillBefore);
        QVERIFY(colorBytes(rowPass(root.get(), kCellsUnder, 1, 0)) != manningsBefore);

        // Moving the Manning's row under the elevation row swaps the groups.
        QSGNode *g0 = childAt(under, 0);
        QSGNode *g1 = childAt(under, 1);
        QVERIFY(layer.moveSublayer(layer.sublayers().indexOf(mannings),
                                   layer.sublayers().indexOf(layer.meshFillSublayer())));
        QCOMPARE(layer.sublayers().indexOf(mannings), 0);
        root.reset(static_cast<QSGTransformNode *>(renderer->sync(root.release())));
        under = childAt(root.get(), kCellsUnder);
        QCOMPARE(childAt(under, 0), g1);
        QCOMPARE(childAt(under, 1), g0);
        writeJson(QStringLiteral("two_cell_rows.json"),
                  {{"groups", childCount(under)},
                   {"fillVertices", vertexCount(rowPass(root.get(), kCellsUnder, 1, 0))},
                   {"manningsVertices", vertexCount(rowPass(root.get(), kCellsUnder, 0, 0))}});
    }

    /** @brief A Manning's row contours the area-weighted corner averages: smooth bands cut the
     *  triangles while flat bands fill each cell; contour lines appear; the elevation row keeps
     *  contouring z. */
    void contourRow_byManningsUsesCornerAverages()
    {
        SWMM2DMeshLayer layer(stripMesh(), QStringLiteral("contours.2dm"));
        auto *mannings = layer.addCellSublayer("mannings");
        QVERIFY(mannings);
        prepare(layer, {mannings});
        auto *st = mannings->fillStyle();
        st->setFill(false);
        st->setFilledContours(true);
        st->setIsolines(true);
        st->bandStyle()->setSmoothBands(false);
        auto renderer = attach(layer);
        std::unique_ptr<QSGTransformNode> root(static_cast<QSGTransformNode *>(renderer->sync()));
        QCOMPARE(vertexCount(rowPass(root.get(), kCellsUnder, 1, 0)), 0); // fill off
        const int flat = vertexCount(rowPass(root.get(), kCellsUnder, 1, 1));
        QVERIFY2(flat > 0 && flat % 3 == 0 && flat <= 12, qPrintable(QString::number(flat)));
        const int lines = vertexCount(rowPass(root.get(), kCellsOver, 1, 0));
        QVERIFY2(lines > 0, "contour lines through the corner averages");

        st->bandStyle()->setSmoothBands(true);
        root.reset(static_cast<QSGTransformNode *>(renderer->sync(root.release())));
        const int smooth = vertexCount(rowPass(root.get(), kCellsUnder, 1, 1));
        QVERIFY2(smooth > flat,
                 qPrintable(QStringLiteral("smooth %1 flat %2").arg(smooth).arg(flat)));

        // The elevation row contours z independently (its own levels and cache).
        auto *fill = layer.meshFillSublayer();
        fill->setVisible(true);
        fill->fillStyle()->setFill(false);
        fill->fillStyle()->setIsolines(true);
        root.reset(static_cast<QSGTransformNode *>(renderer->sync(root.release())));
        const int zLines = vertexCount(rowPass(root.get(), kCellsOver, 0, 0));
        QVERIFY(zLines > 0);
        QCOMPARE(vertexCount(rowPass(root.get(), kCellsOver, 1, 0)), lines);
        writeJson(QStringLiteral("contour_row.json"), {{"flatBandVertices", flat},
                                                       {"smoothBandVertices", smooth},
                                                       {"manningsLineVertices", lines},
                                                       {"elevationLineVertices", zLines}});
    }

    /** @brief A categorical row fills by category and never contours. */
    void categoricalRow_drawsNoContours()
    {
        SWMM2DMeshLayer layer(stripMesh(), QStringLiteral("category.2dm"));
        auto *tag = layer.addCellSublayer("tag");
        QVERIFY(tag && tag->fillStyle()->colorsByCategory());
        prepare(layer, {tag});
        tag->fillStyle()->setFilledContours(true);
        tag->fillStyle()->setIsolines(true);
        auto renderer = attach(layer);
        std::unique_ptr<QSGTransformNode> root(static_cast<QSGTransformNode *>(renderer->sync()));
        QCOMPARE(vertexCount(rowPass(root.get(), kCellsUnder, 1, 0)), 12);
        QCOMPARE(colorsOf(rowPass(root.get(), kCellsUnder, 1, 0)).size(), 2); // LAWN, PAD
        QCOMPARE(vertexCount(rowPass(root.get(), kCellsUnder, 1, 1)), 0);
        QCOMPARE(vertexCount(rowPass(root.get(), kCellsOver, 1, 0)), 0);
    }

    /** @brief A keyed edge row colors and widens by an attribute into its colored node and
     *  hides a hidden category; the legacy row keeps its thin flat wireframe. */
    void edgeRow_colorAndWidthByAttribute_legacyRowUnchanged()
    {
        SWMM2DMeshLayer layer(stripMesh(), QStringLiteral("edges.2dm"));
        auto *length = layer.addEdgeSublayer("Length");
        QVERIFY(length);
        auto *boundary = layer.addEdgeSublayer("Boundary");
        QVERIFY(boundary && boundary->edgeStyle()->colorsByCategory());
        prepare(layer, {layer.meshEdgeSublayer(), length, boundary});
        layer.meshEdgeSublayer()->edgeStyle()->setLineWidthPx(2);
        length->edgeStyle()->setWidthByAttributeKey("Length");
        length->edgeStyle()->setWidthMinPx(1);
        length->edgeStyle()->setWidthMaxPx(5);
        boundary->edgeStyle()->setCategoryHidden(1, true); // boundary edges hidden
        auto renderer = attach(layer);
        std::unique_ptr<QSGTransformNode> root(static_cast<QSGTransformNode *>(renderer->sync()));
        QCOMPARE(childCount(childAt(root.get(), kEdgeRows)), 3);
        // Legacy row: nine edges as thin flat quads; nothing colored.
        QCOMPARE(vertexCount(rowPass(root.get(), kEdgeRows, 0, 0)), 54);
        QCOMPARE(vertexCount(rowPass(root.get(), kEdgeRows, 0, 1)), 0);
        QCOMPARE(vertexCount(rowPass(root.get(), kEdgeRows, 0, 2)), 0);
        auto *thin = rowPass(root.get(), kEdgeRows, 0, 0);
        QCOMPARE(static_cast<QSGFlatColorMaterial *>(thin->material())->color(),
                 layer.meshEdgeSublayer()->edgeStyle()->color());
        // Length row: nine colored quads, two colors (1 and √2), widths 1 px .. 5 px.
        QCOMPARE(vertexCount(rowPass(root.get(), kEdgeRows, 1, 0)), 0);
        QCOMPARE(vertexCount(rowPass(root.get(), kEdgeRows, 1, 1)), 0);
        auto *colored = rowPass(root.get(), kEdgeRows, 1, 2);
        QCOMPARE(vertexCount(colored), 54);
        QCOMPARE(colorsOf(colored).size(), 2);
        const QVector<double> widths = quadWidthsPx(root.get(), colored);
        QCOMPARE(widths.size(), 9);
        const auto [lo, hi] = std::minmax_element(widths.cbegin(), widths.cend());
        QVERIFY2(std::abs(*lo - 1.0) < .05, qPrintable(QString::number(*lo)));
        QVERIFY2(std::abs(*hi - 5.0) < .05, qPrintable(QString::number(*hi)));
        // Boundary row: only the three interior edges (category "No") are drawn.
        QCOMPARE(vertexCount(rowPass(root.get(), kEdgeRows, 2, 2)), 18);
        writeJson(QStringLiteral("edge_rows.json"),
                  {{"legacyThinVertices", 54},
                   {"lengthColoredVertices", vertexCount(colored)},
                   {"minWidthPx", *lo},
                   {"maxWidthPx", *hi},
                   {"interiorOnlyVertices", vertexCount(rowPass(root.get(), kEdgeRows, 2, 2))}});
    }

    /** @brief A vertex row colors its markers by a category (no-data included), sizes them by
     *  elevation and drops a hidden category. */
    void vertexRow_colorByTagAndSizeByElevation()
    {
        SWMM2DMeshLayer layer(stripMesh(), QStringLiteral("vertices.2dm"));
        auto *tag = layer.addVertexSublayer("tag");
        QVERIFY(tag && tag->nodeStyle()->colorsByCategory());
        prepare(layer, {tag});
        auto *st = tag->nodeStyle();
        st->setShape(MeshNodeStyle::Square);
        st->setOutlineColor(Qt::transparent);
        st->setSizeByAttributeKey("z");
        st->setSizeMinPx(2);
        st->setSizeMaxPx(10);
        auto renderer = attach(layer);
        std::unique_ptr<QSGTransformNode> root(static_cast<QSGTransformNode *>(renderer->sync()));
        QCOMPARE(childCount(childAt(root.get(), kVertexRows)), 2);
        QCOMPARE(vertexCount(geometryAt(childAt(root.get(), kVertexRows), 0)), 0); // legacy hidden
        auto *markers = geometryAt(childAt(root.get(), kVertexRows), 1);
        QCOMPARE(vertexCount(markers), 36);    // six squares
        QCOMPARE(colorsOf(markers).size(), 3); // A, B, no data
        const QVector<double> extents = markerExtentsPx(root.get(), markers);
        QCOMPARE(extents.size(), 6);
        const auto [lo, hi] = std::minmax_element(extents.cbegin(), extents.cend());
        QVERIFY2(std::abs(*lo - 2.0) < .05, qPrintable(QString::number(*lo)));
        QVERIFY2(std::abs(*hi - 10.0) < .05, qPrintable(QString::number(*hi)));

        st->setCategoryHidden(0, true); // tag A
        root.reset(static_cast<QSGTransformNode *>(renderer->sync(root.release())));
        QCOMPARE(vertexCount(geometryAt(childAt(root.get(), kVertexRows), 1)), 24);
        writeJson(QStringLiteral("vertex_row.json"),
                  {{"markerVertices", 36}, {"minExtentPx", *lo}, {"maxExtentPx", *hi}});
    }

    /** @brief Removing a row removes its node groups from every container. */
    void rowRemoval_prunesNodes()
    {
        SWMM2DMeshLayer layer(stripMesh(), QStringLiteral("prune.2dm"));
        auto *cell = layer.addCellSublayer("mannings");
        auto *edge = layer.addEdgeSublayer("Length");
        auto *vertex = layer.addVertexSublayer("z");
        QVERIFY(cell && edge && vertex);
        prepare(layer, {cell, edge, vertex});
        auto renderer = attach(layer);
        std::unique_ptr<QSGTransformNode> root(static_cast<QSGTransformNode *>(renderer->sync()));
        QCOMPARE(childCount(childAt(root.get(), kCellsUnder)), 2);
        QCOMPARE(childCount(childAt(root.get(), kCellsOver)), 2);
        QCOMPARE(childCount(childAt(root.get(), kCellLabels)), 2);
        QCOMPARE(childCount(childAt(root.get(), kEdgeRows)), 2);
        QCOMPARE(childCount(childAt(root.get(), kVertexRows)), 2);
        const QString cellId = cell->id(), edgeId = edge->id(), vertexId = vertex->id();
        QVERIFY(layer.removeMeshSublayer(cellId));
        QVERIFY(layer.removeMeshSublayer(edgeId));
        QVERIFY(layer.removeMeshSublayer(vertexId));
        root.reset(static_cast<QSGTransformNode *>(renderer->sync(root.release())));
        QCOMPARE(childCount(childAt(root.get(), kCellsUnder)), 1);
        QCOMPARE(childCount(childAt(root.get(), kCellsOver)), 1);
        QCOMPARE(childCount(childAt(root.get(), kCellLabels)), 1);
        QCOMPARE(childCount(childAt(root.get(), kEdgeRows)), 1);
        QCOMPARE(childCount(childAt(root.get(), kVertexRows)), 1);
        // The fixed passes keep their positions.
        QCOMPARE(childCount(root.get()), 19);
    }

    /** @brief The LOD intents come from any visible row: a hidden legacy row does not stop a
     *  visible attribute row of the same kind from drawing. */
    void lodFlags_anyVisibleRow()
    {
        SWMM2DMeshLayer layer(stripMesh(), QStringLiteral("lod.2dm"));
        auto *cell = layer.addCellSublayer("mannings");
        auto *edge = layer.addEdgeSublayer("Length");
        auto *vertex = layer.addVertexSublayer("z");
        QVERIFY(cell && edge && vertex);
        prepare(layer, {cell, edge, vertex});
        auto renderer = attach(layer);
        std::unique_ptr<QSGTransformNode> root(static_cast<QSGTransformNode *>(renderer->sync()));
        QCOMPARE(vertexCount(rowPass(root.get(), kCellsUnder, 0, 0)), 0);
        QCOMPARE(vertexCount(rowPass(root.get(), kCellsUnder, 1, 0)), 12);
        QCOMPARE(vertexCount(rowPass(root.get(), kEdgeRows, 0, 0)), 0);
        QCOMPARE(vertexCount(rowPass(root.get(), kEdgeRows, 1, 2)), 54);
        QCOMPARE(vertexCount(geometryAt(childAt(root.get(), kVertexRows), 0)), 0);
        QVERIFY(vertexCount(geometryAt(childAt(root.get(), kVertexRows), 1)) > 0);

        cell->setVisible(false);
        edge->setVisible(false);
        vertex->setVisible(false);
        root.reset(static_cast<QSGTransformNode *>(renderer->sync(root.release())));
        QCOMPARE(vertexCount(rowPass(root.get(), kCellsUnder, 1, 0)), 0);
        QCOMPARE(vertexCount(rowPass(root.get(), kEdgeRows, 1, 2)), 0);
        QCOMPARE(vertexCount(geometryAt(childAt(root.get(), kVertexRows), 1)), 0);
    }

    /** @brief The QPainter fallback draws the same rows and toggles: a hidden legacy fill with a
     *  visible attribute row paints; a keyed edge row and a vertex row paint; all hidden paints
     *  nothing. Images land in the output folder. */
    void cpuFallback_matchesToggles()
    {
        SWMM2DMeshLayer layer(stripMesh(), QStringLiteral("fallback.2dm"));
        auto *cell = layer.addCellSublayer("mannings");
        auto *edge = layer.addEdgeSublayer("Length");
        auto *vertex = layer.addVertexSublayer("tag");
        QVERIFY(cell && edge && vertex);
        prepare(layer, {});
        QVERIFY(!layer.qsgOwnsRendering());
        const QImage none = paintFallback(layer);
        QCOMPARE(paintedPixels(none), 0);

        cell->setVisible(true);
        const QImage fill = paintFallback(layer);
        QVERIFY(paintedPixels(fill) > 1000);
        fill.save(QDir(outputDir()).filePath(QStringLiteral("fallback_mannings_fill.png")));
        cell->fillStyle()->setFill(false);
        cell->fillStyle()->setIsolines(true);
        const QImage lines = paintFallback(layer);
        const int linePixels = paintedPixels(lines);
        QVERIFY(linePixels > 0 && linePixels < paintedPixels(fill));
        lines.save(QDir(outputDir()).filePath(QStringLiteral("fallback_mannings_lines.png")));
        cell->setVisible(false);

        edge->edgeStyle()->setWidthByAttributeKey("Length");
        edge->edgeStyle()->setWidthMinPx(1);
        edge->edgeStyle()->setWidthMaxPx(5);
        edge->setVisible(true);
        const QImage edges = paintFallback(layer);
        QVERIFY(paintedPixels(edges) > 0);
        edges.save(QDir(outputDir()).filePath(QStringLiteral("fallback_edge_row.png")));
        edge->setVisible(false);

        vertex->setVisible(true);
        const QImage markers = paintFallback(layer);
        QVERIFY(paintedPixels(markers) > 0);
        markers.save(QDir(outputDir()).filePath(QStringLiteral("fallback_vertex_row.png")));
        vertex->setVisible(false);
        QCOMPARE(paintedPixels(paintFallback(layer)), 0);
        writeJson(QStringLiteral("fallback.json"), {{"fillPixels", paintedPixels(fill)},
                                                    {"linePixels", linePixels},
                                                    {"edgePixels", paintedPixels(edges)},
                                                    {"markerPixels", paintedPixels(markers)}});
    }
};

QTEST_MAIN(TestMeshRowRendering)
#include "test_meshrowrendering.moc"
