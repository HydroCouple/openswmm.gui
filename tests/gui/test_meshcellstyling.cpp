/**
 * @file      test_meshcellstyling.cpp
 * @brief     Mesh cell-data styling (workplans/MESH_CELL_DATA_STYLING_AND_CENTROID_RELATION_2026-12-03.md):
 *            the attribute catalog mirrors the cell table, the layer values the new keys, the
 *            renderer honors category overrides, hidden categories and attribute-sampled quantile
 *            edges, the legend lists the fill's rows with a ramp tag, cell labels appear only at
 *            close zoom, and the Cell Fill tab's controls write the style.
 *            Outputs go to SWMMVIS_MESH_CELL_STYLING_OUTPUT.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "layers/swmm2dmeshlayer.h"
#include "map/legendcontent.h"
#include "map/mapextent.h"
#include "map/swmm2dmeshqsgrenderer.h"
#include "mesh/meshresult.h"
#include "render/classificationscheme.h"
#include "render/meshattributes.h"
#include "render/sublayers/meshedgesublayer.h"
#include "render/sublayers/meshfillsublayer.h"
#include "render/sublayers/meshnodesublayer.h"
#include "ui/dialogs/swmm2dmeshstylepanel.h"
#include "ui/panels/meshattributetablemodel.h"
#include "ui/panels/swmmattributetablemodel.h"
#include "ui/widgets/classificationeditor.h"
#include "ui/widgets/colorbutton.h"
#include "ui/widgets/meshcategoryclasseditor.h"

#include <QAccessible>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QImage>
#include <QPushButton>
#include <QQuickWindow>
#include <QSGGeometryNode>
#include <QSGSimpleTextureNode>
#include <QSignalSpy>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QTableWidget>
#include <QTabWidget>
#include <QTreeView>
#include <QtTest>

#include <cmath>
#include <memory>

using namespace OpenSWMM::Render;
using openswmmvis::ui::ClassificationEditor;
using openswmmvis::ui::ColorButton;
using openswmmvis::ui::MeshCategoryClassEditor;
using openswmmvis::ui::Swmm2DMeshStylePanel;

namespace
{

QString outputDir()
{
    const QString dir =
        qEnvironmentVariable("SWMMVIS_MESH_CELL_STYLING_OUTPUT",
                             QDir::currentPath() + "/tests/gui/data/output_meshcellstyling");
    QDir().mkpath(dir);
    return dir;
}

class MeshRenderer : public SWMM2DMeshQSGRenderer
{
public:
    using SWMM2DMeshQSGRenderer::SWMM2DMeshQSGRenderer;
    QSGNode *sync(QSGNode *old = nullptr) { return updatePaintNode(old, nullptr); }
};

/** @brief Visit every geometry node under root. */
template <typename F> void forEachGeometry(QSGNode *root, F &&visit)
{
    QVector<QSGNode *> pending{root};
    for (qsizetype n = 0; n < pending.size(); ++n) {
        for (auto *c = pending[n]->firstChild(); c; c = c->nextSibling())
            pending.append(c);
        if (pending[n]->type() == QSGNode::GeometryNodeType)
            if (auto *g = static_cast<QSGGeometryNode *>(pending[n]); g->geometry())
                visit(g);
    }
}
/** @return Per-vertex-colored vertices that satisfy pred. */
template <typename P> int coloredWhere(QSGNode *root, P &&pred)
{
    int count = 0;
    forEachGeometry(root, [&](QSGGeometryNode *g) {
        // Label textures also carry two attributes (position + texcoord).
        if (g->geometry()->attributeCount() != 2 || dynamic_cast<QSGSimpleTextureNode *>(g))
            return;
        const auto *v = g->geometry()->vertexDataAsColoredPoint2D();
        for (int i = 0; i < g->geometry()->vertexCount(); ++i)
            if (pred(v[i]))
                ++count;
    });
    return count;
}
int coloredVertices(QSGNode *root)
{
    return coloredWhere(root, [](const QSGGeometry::ColoredPoint2D &) { return true; });
}
/** @return Texture nodes under root (the cell labels, when no isoline labels are shown). */
int textureNodes(QSGNode *root)
{
    int count = 0;
    forEachGeometry(root, [&](QSGGeometryNode *g) {
        if (dynamic_cast<QSGSimpleTextureNode *>(g))
            ++count;
    });
    return count;
}
/** @return Vertex count per distinct opaque color. */
QHash<QRgb, int> colorHistogram(QSGNode *root)
{
    QHash<QRgb, int> out;
    forEachGeometry(root, [&](QSGGeometryNode *g) {
        if (g->geometry()->attributeCount() != 2)
            return;
        const auto *v = g->geometry()->vertexDataAsColoredPoint2D();
        for (int i = 0; i < g->geometry()->vertexCount(); ++i)
            ++out[qRgb(v[i].r, v[i].g, v[i].b)];
    });
    return out;
}

/** @brief Two triangles on a unit square with bed z = x + y; tags LAWN (cell 0) and PAD. */
mesh::MeshResult squareMesh()
{
    mesh::MeshResult mesh;
    for (const QPointF &p : {QPointF(0, 0), QPointF(1, 0), QPointF(0, 1), QPointF(1, 1)}) {
        mesh::MeshVertex v;
        v.xy = p;
        v.z = p.x() + p.y();
        mesh.vertices.append(v);
    }
    mesh::MeshTriangle a, b;
    a.v0 = 0, a.v1 = 1, a.v2 = 3;
    b.v0 = 0, b.v1 = 3, b.v2 = 2;
    a.tag = QStringLiteral("LAWN");
    b.tag = QStringLiteral("PAD");
    mesh.triangles = {a, b};
    mesh.ok = true;
    return mesh;
}
/** @brief Four flat triangles over 0..2 × 0..1 with Manning's n 0.01, 0.02, 0.03, 0.10;
 *  the left pair tagged LAWN, the right pair PAD. */
mesh::MeshResult stripMesh()
{
    mesh::MeshResult mesh;
    for (const QPointF &p : {QPointF(0, 0), QPointF(1, 0), QPointF(2, 0), QPointF(0, 1),
                             QPointF(1, 1), QPointF(2, 1)}) {
        mesh::MeshVertex v;
        v.xy = p;
        v.z = 5.0;
        mesh.vertices.append(v);
    }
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
/** @brief nx × ny grid cells over 0..2 × 0..1, two triangles each, bed z = x + y. */
mesh::MeshResult gridMesh(int nx, int ny)
{
    mesh::MeshResult mesh;
    for (int j = 0; j <= ny; ++j)
        for (int i = 0; i <= nx; ++i) {
            mesh::MeshVertex v;
            v.xy = QPointF(2.0 * i / nx, 1.0 * j / ny);
            v.z = v.xy.x() + v.xy.y();
            mesh.vertices.append(v);
        }
    const auto at = [nx](int i, int j) { return j * (nx + 1) + i; };
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
            mesh::MeshTriangle a, b;
            a.v0 = at(i, j), a.v1 = at(i + 1, j), a.v2 = at(i + 1, j + 1);
            b.v0 = at(i, j), b.v1 = at(i + 1, j + 1), b.v2 = at(i, j + 1);
            mesh.triangles.append(a);
            mesh.triangles.append(b);
        }
    mesh.ok = true;
    return mesh;
}
/** @brief Show only the fill, drawn flat at any zoom. */
void showFillOnly(SWMM2DMeshLayer &layer)
{
    layer.setActiveMesh(true);
    layer.setEdgeZoomMinCellPx(0);
    layer.setVertexZoomMinCellPx(0);
    for (auto *sub : layer.sublayers())
        sub->setVisible(false);
    layer.meshFillSublayer()->setVisible(true);
    layer.meshEdgeSublayer()->edgeStyle()->setUseSlopeDrivenWidth(false);
    layer.meshFillSublayer()->fillStyle()->setHillshadeStrength(0);
}
template <typename R> void attach(R &renderer, SWMM2DMeshLayer &layer, const MapExtent &extent)
{
    renderer.setWidth(360);
    renderer.setHeight(360);
    renderer.setMapExtent(extent);
    renderer.setLayer(&layer);
}
template <class T> T *child(QWidget &w, const char *name)
{
    return w.findChild<T *>(QLatin1String(name));
}
QString accessibleName(QWidget *w)
{
    auto *iface = QAccessible::queryAccessibleInterface(w);
    return iface ? iface->text(QAccessible::Name) : QString();
}
/** @return The panel's row-tree model. */
QStandardItemModel *rowModel(QWidget &panel)
{
    auto *tree = panel.findChild<QTreeView *>("meshRowList");
    return tree ? qobject_cast<QStandardItemModel *>(tree->model()) : nullptr;
}
/** @return The top-level heading named @p text, or null. */
QStandardItem *headingNamed(QStandardItemModel *model, const QString &text)
{
    for (int r = 0; model && r < model->rowCount(); ++r)
        if (model->item(r)->text() == text)
            return model->item(r);
    return nullptr;
}
/** @return The item with id @p id at any level, or null. */
QStandardItem *itemWithId(QStandardItemModel *model, const QString &id)
{
    if (!model || model->rowCount() == 0)
        return nullptr;
    const auto hits = model->match(model->index(0, 0), Qt::UserRole, id, 1,
                                   Qt::MatchExactly | Qt::MatchRecursive);
    return hits.isEmpty() ? nullptr : model->itemFromIndex(hits.first());
}
/** @return The id of the selected tree item. */
QString currentId(QWidget &panel)
{
    auto *tree = panel.findChild<QTreeView *>("meshRowList");
    return tree ? tree->currentIndex().data(Qt::UserRole).toString() : QString();
}

} // namespace

class TestMeshCellStyling : public QObject
{
    Q_OBJECT

private slots:
    /*! Every catalog key (elevation excepted) is a cell-table column with the same header. */
    void catalog_mirrorsTableColumns()
    {
        SWMM2DMeshLayer layer(squareMesh(), QStringLiteral("catalog.2dm"));
        MeshAttributeTableModel model;
        model.setSource(&layer, MeshAttributeTableModel::Kind::Cell);
        const QList<openswmmvis::ColumnSpec> columns = model.columnSpecs();
        QVERIFY(!columns.isEmpty());
        int matched = 0;
        for (const MeshAttribute &a : meshCellAttributes()) {
            if (a.key == MeshFillStyle::kElevationKey)
                continue;
            const QString key = QString::fromUtf8(a.key);
            const auto it =
                std::find_if(columns.begin(), columns.end(),
                             [&key](const openswmmvis::ColumnSpec &c) { return c.key == key; });
            QVERIFY2(it != columns.end(), qPrintable("not a cell-table column: " + key));
            QCOMPARE(it->label, a.label);
            ++matched;
        }
        QVERIFY(matched >= 6);
        QCOMPARE(meshCellAttributes().first().key, QByteArray("elevation"));
        QVERIFY(meshCellAttribute("tag") &&
                meshCellAttribute("tag")->kind == MeshAttribute::Kind::Category);
        QVERIFY(meshCellAttribute("mannings") &&
                meshCellAttribute("mannings")->kind == MeshAttribute::Kind::Numeric);
        QVERIFY(!meshCellAttribute("no.such.key"));
    }

    /*! Area, Vertices, coupled count, ownership source and tags value through the layer. */
    void values_forNewKeys()
    {
        auto mesh = squareMesh();
        mesh::CellCoupling c;
        c.tri = 0;
        c.nodeId = QStringLiteral("J1");
        mesh.cellCouplings.append(c);
        mesh.infiltrationSource = {QStringLiteral("Engine"), QString()};
        SWMM2DMeshLayer layer(mesh, QStringLiteral("values.2dm"));

        const auto &area = layer.cellAttributeValues("Area");
        QCOMPARE(area.size(), 2);
        QVERIFY(std::abs(area[0] - .5f) < 1e-6f && std::abs(area[1] - .5f) < 1e-6f);

        const auto &verts = layer.cellAttributeValues("Vertices");
        QCOMPARE(verts.size(), 2);
        QCOMPARE(layer.cellAttributeCategoryNames("Vertices").size(), 2);
        QCOMPARE(layer.cellAttributeCategoryNames("Vertices").at(int(verts[0])),
                 QStringLiteral("Triangle"));

        const auto &coupled = layer.cellAttributeValues("coupledCount");
        QCOMPARE(coupled.size(), 2);
        QCOMPARE(coupled[0], 1.f);
        QCOMPARE(coupled[1], 0.f);

        const auto &owner = layer.cellAttributeValues("ownerSource");
        QCOMPARE(owner.size(), 2);
        QCOMPARE(layer.cellAttributeCategoryNames("ownerSource"), QStringList{"Engine"});
        QCOMPARE(owner[0], 0.f);
        QVERIFY(std::isnan(owner[1]));

        const auto &tags = layer.cellAttributeValues("tag");
        QCOMPARE(layer.cellAttributeCategoryNames("tag"), (QStringList{"LAWN", "PAD"}));
        QCOMPARE(tags[0], 0.f);
        QCOMPARE(tags[1], 1.f);

        const auto &origin = layer.cellAttributeValues("infilOrigin");
        QCOMPARE(origin.size(), 2);
        QVERIFY(std::isnan(origin[0]) && std::isnan(origin[1]));

        double lo = 0, hi = 0;
        QVERIFY(layer.cellAttributeRange("coupledCount", &lo, &hi));
        QCOMPARE(lo, 0.0);
        QCOMPARE(hi, 1.0);
        QVERIFY(!layer.cellAttributeRange("mannings", &lo, &hi)); // unset everywhere
        QVERIFY(layer.cellAttributeValues("no.such.key").isEmpty());
    }

    /*! A picked category color reaches the drawn cells; a hidden category is not drawn. */
    void renderer_categoryOverrideAndHiddenCategory()
    {
        SWMM2DMeshLayer layer(squareMesh(), QStringLiteral("categories.2dm"));
        showFillOnly(layer);
        auto *st = layer.meshFillSublayer()->fillStyle();
        st->setColorByAttributeKey("tag");
        QVERIFY(st->colorsByCategory());
        MeshRenderer renderer;
        attach(renderer, layer, MapExtent(-.1, -.1, 1.1, 1.1));
        std::unique_ptr<QSGNode> root(renderer.sync());
        QCOMPARE(coloredVertices(root.get()), 6);

        const auto reddish = [](const QSGGeometry::ColoredPoint2D &v) {
            return v.r > 2 * v.g && v.r > 2 * v.b;
        };
        QCOMPARE(coloredWhere(root.get(), reddish), 0);
        st->setCategoryColor(0, QColor(220, 0, 0)); // LAWN
        root.reset(renderer.sync(root.release()));
        QCOMPARE(coloredWhere(root.get(), reddish), 3);

        st->setCategoryHidden(1, true); // PAD
        root.reset(renderer.sync(root.release()));
        QCOMPARE(coloredVertices(root.get()), 3);
        QCOMPARE(coloredWhere(root.get(), reddish), 3);

        st->setCategoryHidden(1, false);
        st->resetCategoryColors();
        root.reset(renderer.sync(root.release()));
        QCOMPARE(coloredVertices(root.get()), 6);
        QCOMPARE(coloredWhere(root.get(), reddish), 0);
    }

    /*! Quantile edges come from the attribute's own values: two classes split 2/2 on
     *  Manning's n {0.01, 0.02, 0.03, 0.10} (equal interval would split 3/1). */
    void renderer_quantileEdgesUseAttributeSamples()
    {
        SWMM2DMeshLayer layer(stripMesh(), QStringLiteral("quantile.2dm"));
        showFillOnly(layer);
        auto *st = layer.meshFillSublayer()->fillStyle();
        st->setColorByAttributeKey("mannings");
        auto sc = st->scheme();
        sc.setMode(ClassificationScheme::ClassMode::Classified);
        sc.setClassCount(2);
        sc.setMethod(BinMethod::Quantile);
        st->setScheme(sc);

        MeshRenderer renderer;
        attach(renderer, layer, MapExtent(-.1, -.1, 2.1, 1.1));
        std::unique_ptr<QSGNode> root(renderer.sync());
        QCOMPARE(coloredVertices(root.get()), 12);
        QHash<QRgb, int> hist = colorHistogram(root.get());
        QCOMPARE(hist.size(), 2);
        for (auto it = hist.cbegin(); it != hist.cend(); ++it)
            QCOMPARE(it.value(), 6);

        sc.setMethod(BinMethod::EqualInterval);
        st->setScheme(sc);
        root.reset(renderer.sync(root.release()));
        hist = colorHistogram(root.get());
        QCOMPARE(hist.size(), 2);
        QSet<int> counts;
        for (auto it = hist.cbegin(); it != hist.cend(); ++it)
            counts.insert(it.value());
        QCOMPARE(counts, (QSet<int>{3, 9}));
    }

    /*! The legend overlay/dock path lists the fill's rows: a ramp-tagged block for a
     *  continuous numeric attribute, one named row per category for a categorical one. */
    void legendItemsFor_meshListsFillRows_rampTagged()
    {
        SWMM2DMeshLayer layer(squareMesh(), QStringLiteral("legend.2dm"));
        auto *fill = layer.meshFillSublayer();
        auto rows = openswmmvis::map::LegendContent::legendItemsFor(&layer);
        int fillRows = 0, ramped = 0;
        for (const LegendSymbolItem &row : rows)
            if (row.sublayerId == fill->id()) {
                ++fillRows;
                if (row.rampId != 0)
                    ++ramped;
            }
        QVERIFY2(fillRows >= 6, qPrintable(QString::number(fillRows)));
        QVERIFY(ramped >= 6);

        fill->fillStyle()->setColorByAttributeKey("tag");
        const auto fillLabels = [&] {
            QStringList labels;
            for (const LegendSymbolItem &row :
                 openswmmvis::map::LegendContent::legendItemsFor(&layer))
                if (row.sublayerId == fill->id())
                    labels << row.label;
            return labels;
        };
        const QStringList tagRows{"LAWN", "PAD"};
        QTRY_COMPARE(fillLabels(), tagRows);

        fill->fillStyle()->setCategoryLabel(1, QStringLiteral("Pavement"));
        fill->fillStyle()->setCategoryHidden(0, true);
        QCOMPARE(fillLabels(), QStringList{"Pavement"});
    }

    /*! Cell labels are texture nodes: one per cell at close zoom, none when the cells are
     *  under ~40 × 40 px or labels are off, and at most 400 per view. The renderer needs a
     *  window for the textures, so the item lives (hidden) in a shown QQuickWindow and the
     *  test syncs it directly; grabWindow() is blank under the offscreen QPA. */
    void renderer_cellLabelsAppearAtCloseZoomOnly()
    {
        QQuickWindow window;
        window.resize(64, 64);
        window.show();
        if (!QTest::qWaitForWindowExposed(&window) ||
            !QTest::qWaitFor([&] { return window.isSceneGraphInitialized(); }, 10000))
            QSKIP("No scene graph on this platform");

        SWMM2DMeshLayer layer(stripMesh(), QStringLiteral("labels.2dm"));
        showFillOnly(layer);
        auto *st = layer.meshFillSublayer()->fillStyle();
        st->setColorByAttributeKey("mannings");
        st->setShowLabels(true);
        auto *renderer = new MeshRenderer(window.contentItem());
        renderer->setVisible(false); // the window's own frames leave it alone
        QVERIFY(renderer->window() == &window);
        attach(*renderer, layer, MapExtent(-.1, -.1, 2.1, 1.1));
        std::unique_ptr<QSGNode> root(renderer->sync());
        QCOMPARE(coloredVertices(root.get()), 12);
        QCOMPARE(textureNodes(root.get()), 4);

        renderer->setMapExtent(MapExtent(-60, -60, 62, 61)); // cells a few px wide
        root.reset(renderer->sync(root.release()));
        QCOMPARE(textureNodes(root.get()), 0);

        renderer->setMapExtent(MapExtent(-.1, -.1, 2.1, 1.1));
        st->setShowLabels(false);
        root.reset(renderer->sync(root.release()));
        QCOMPARE(textureNodes(root.get()), 0);
        st->setShowLabels(true);
        st->setLabelFontPt(12); // a style change re-rasterizes, still one per cell
        root.reset(renderer->sync(root.release()));
        QCOMPARE(textureNodes(root.get()), 4);

        // 484 cells of ~3400 px² at 2000 px: the budget caps the labels at 400.
        SWMM2DMeshLayer grid(gridMesh(22, 11), QStringLiteral("labels-grid.2dm"));
        showFillOnly(grid);
        grid.meshFillSublayer()->fillStyle()->setShowLabels(true);
        auto *big = new MeshRenderer(window.contentItem());
        big->setVisible(false);
        big->setWidth(2000);
        big->setHeight(1000);
        big->setMapExtent(MapExtent(-.1, -.05, 2.1, 1.05));
        big->setLayer(&grid);
        std::unique_ptr<QSGNode> gridRoot(big->sync());
        QCOMPARE(coloredVertices(gridRoot.get()), 484 * 3);
        QCOMPARE(textureNodes(gridRoot.get()), 400);
        big->setWidth(360); // ~110 px² per cell: none labeled
        big->setHeight(180);
        gridRoot.reset(big->sync(gridRoot.release()));
        QCOMPARE(textureNodes(gridRoot.get()), 0);

        gridRoot.reset();
        root.reset();
        delete big;
        delete renderer;
        window.close();
    }

    /*! The Cells group lists the Bed elevation row checked, then every other catalog attribute
     *  as an unchecked offer in catalog order; Edges and Vertices list their uniform rows and
     *  their catalogs; the first cell row opens by default; there is no Add button. */
    void panel_cellsGroupListsRowsThenOffers()
    {
        SWMM2DMeshLayer layer(squareMesh(), QStringLiteral("panel.2dm"));
        Swmm2DMeshStylePanel panel(&layer);
        for (auto *button : panel.findChildren<QPushButton *>())
            QVERIFY2(!button->text().contains(QStringLiteral("Add")), qPrintable(button->text()));
        auto *model = rowModel(panel);
        QVERIFY(model);
        QCOMPARE(model->rowCount(), 4); // Vertices, Edges, Cells, Layer
        auto *cells = headingNamed(model, QStringLiteral("Cells"));
        QVERIFY(cells);
        const auto &catalog = meshCellAttributes();
        QCOMPARE(cells->rowCount(), int(catalog.size())); // the row + the other attributes
        QCOMPARE(cells->child(0)->data(Qt::UserRole).toString(), QStringLiteral("mesh.fill"));
        QCOMPARE(cells->child(0)->checkState(), Qt::Checked);
        QCOMPARE(cells->child(0)->toolTip(), QStringLiteral("elevation"));
        int offerAt = 1;
        for (const auto &a : catalog) {
            if (a.key == "elevation")
                continue;
            auto *item = cells->child(offerAt++);
            QCOMPARE(item->text(), a.label);
            QCOMPARE(item->data(Qt::UserRole).toString(),
                     QStringLiteral("offer:2:") + QString::fromUtf8(a.key));
            QVERIFY(item->isCheckable());
            QCOMPARE(item->checkState(), Qt::Unchecked);
        }
        QVERIFY(itemWithId(model, QStringLiteral("offer:2:tag")));
        QVERIFY(itemWithId(model, QStringLiteral("offer:2:infil.method")));
        auto *edges = headingNamed(model, QStringLiteral("Edges"));
        QVERIFY(edges);
        QCOMPARE(edges->child(0)->data(Qt::UserRole).toString(), QStringLiteral("mesh.edges"));
        QCOMPARE(edges->rowCount(), 1 + int(meshEdgeAttributes().size()));
        QVERIFY(!itemWithId(model, QStringLiteral("offer:1:"))); // the uniform row exists
        auto *vertices = headingNamed(model, QStringLiteral("Vertices"));
        QVERIFY(vertices);
        QCOMPARE(vertices->child(0)->data(Qt::UserRole).toString(),
                 QStringLiteral("mesh.vertices"));
        QCOMPARE(vertices->rowCount(), 1 + int(meshVertexAttributes().size()));
        QCOMPARE(currentId(panel), QStringLiteral("mesh.fill"));
        QVERIFY(child<QTabWidget>(panel, "meshRowDisplayTabs"));
    }

    /*! A numeric row's page shows the classification editor with every display tab enabled; a
     *  categorical offer adds a row whose page shows the category table and disables the two
     *  contour tabs; the new row lists on top of its group. */
    void panel_categoricalOfferOpensCategoryEditor()
    {
        SWMM2DMeshLayer layer(stripMesh(), QStringLiteral("stack.2dm"));
        Swmm2DMeshStylePanel panel(&layer);
        panel.resize(820, 900);
        QCOMPARE(currentId(panel), QStringLiteral("mesh.fill"));
        QVERIFY(child<ClassificationEditor>(panel, "meshFillClassEditor"));
        QVERIFY(!child<MeshCategoryClassEditor>(panel, "meshFillCategoryEditor"));
        auto *tabs = child<QTabWidget>(panel, "meshRowDisplayTabs");
        QVERIFY(tabs);
        QCOMPARE(tabs->count(), 4);
        for (int i = 0; i < tabs->count(); ++i)
            QVERIFY(tabs->isTabEnabled(i));
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        panel.grab().save(outputDir() + "/panel_numeric.png");

        auto *tagOffer = itemWithId(rowModel(panel), QStringLiteral("offer:2:tag"));
        QVERIFY(tagOffer);
        tagOffer->setCheckState(Qt::Checked);
        QTRY_COMPARE(layer.cellRows().size(), 2); // the add is queued
        auto *tag = layer.cellRows().last();      // painted on top of the elevation row
        QCOMPARE(tag->fillStyle()->colorByAttributeKey(), QByteArray("tag"));
        QVERIFY(tag->fillStyle()->colorsByCategory());
        QCOMPARE(currentId(panel), tag->id());
        auto *catEditor = child<MeshCategoryClassEditor>(panel, "meshFillCategoryEditor");
        QVERIFY(catEditor);
        QVERIFY(!child<ClassificationEditor>(panel, "meshFillClassEditor"));
        QTRY_COMPARE(catEditor->table()->rowCount(), 2); // LAWN, PAD (coalesced refresh)
        tabs = child<QTabWidget>(panel, "meshRowDisplayTabs");
        QVERIFY(tabs);
        QVERIFY(tabs->isTabEnabled(0) && tabs->isTabEnabled(3));
        QVERIFY(!tabs->isTabEnabled(1) && !tabs->isTabEnabled(2));
        auto *cells = headingNamed(rowModel(panel), QStringLiteral("Cells"));
        QVERIFY(cells);
        QCOMPARE(cells->child(0)->data(Qt::UserRole).toString(), tag->id());
        QCOMPARE(cells->child(1)->data(Qt::UserRole).toString(), QStringLiteral("mesh.fill"));
        QVERIFY(!itemWithId(rowModel(panel), QStringLiteral("offer:2:tag")));
        panel.grab().save(outputDir() + "/panel_categorical.png");
    }

    /*! Show, Color and Label cells, the palette combo and Reset write the row's style; leaving
     *  and returning to the row shows the overrides again. */
    void panel_categoryTableWritesOverrides()
    {
        SWMM2DMeshLayer layer(squareMesh(), QStringLiteral("cattable.2dm"));
        auto *tag = layer.addCellSublayer("tag");
        QVERIFY(tag);
        Swmm2DMeshStylePanel panel(&layer);
        QVERIFY(panel.focusSublayer(tag->id()));
        auto *table = child<QTableWidget>(panel, "meshFillCategoryTable");
        auto *palette = child<QComboBox>(panel, "meshFillCategoryPalette");
        auto *reset = child<QPushButton>(panel, "meshFillCategoryReset");
        QVERIFY(table && palette && reset);
        auto *st = tag->fillStyle();
        QTRY_COMPARE(table->rowCount(), 2);
        using Col = MeshCategoryClassEditor;
        QCOMPARE(table->item(0, Col::ColValue)->text(), QStringLiteral("LAWN"));
        QCOMPARE(table->item(1, Col::ColValue)->text(), QStringLiteral("PAD"));
        QCOMPARE(table->item(0, Col::ColCount)->text(), QStringLiteral("1"));
        QCOMPARE(table->item(0, Col::ColShow)->checkState(), Qt::Checked);
        QVERIFY(!reset->isEnabled());

        table->item(0, Col::ColShow)->setCheckState(Qt::Unchecked);
        QVERIFY(!st->categoryVisible(0));
        QVERIFY(st->categoryVisible(1));
        QCoreApplication::processEvents(); // coalesced refresh rebuilds the rows
        QCOMPARE(table->rowCount(), 2);
        QCOMPARE(table->item(0, Col::ColShow)->checkState(), Qt::Unchecked);

        table->item(1, Col::ColColor)->setData(Qt::BackgroundRole, QColor(1, 2, 3));
        QCOMPARE(st->categoryColorOverride(1), QColor(1, 2, 3));
        QCOMPARE(st->categoryColorForValue(1), QColor(1, 2, 3));
        QCoreApplication::processEvents();
        QVERIFY(reset->isEnabled());
        QCOMPARE(table->item(1, Col::ColColor)->data(Qt::BackgroundRole).value<QColor>(),
                 QColor(1, 2, 3));

        table->item(0, Col::ColLabel)->setText(QStringLiteral("Grass"));
        QCOMPARE(st->categoryLabel(0, QStringLiteral("LAWN")), QStringLiteral("Grass"));
        QCoreApplication::processEvents();
        QCOMPARE(table->item(0, Col::ColLabel)->text(), QStringLiteral("Grass"));

        palette->setCurrentIndex(palette->findText(QStringLiteral("Plotly")));
        QCOMPARE(st->categoryPalette(), QStringLiteral("Plotly"));

        reset->click();
        QVERIFY(!st->categoryColorOverride(1).isValid());
        QCoreApplication::processEvents();
        QVERIFY(!reset->isEnabled());
        // Overrides live with the row: another row's page, then this one again, shows them.
        QVERIFY(panel.focusSublayer(QStringLiteral("mesh.fill")));
        QVERIFY(!child<QTableWidget>(panel, "meshFillCategoryTable"));
        QVERIFY(panel.focusSublayer(tag->id()));
        table = child<QTableWidget>(panel, "meshFillCategoryTable");
        QVERIFY(table);
        QTRY_COMPARE(table->rowCount(), 2);
        QCOMPARE(table->item(0, Col::ColShow)->checkState(), Qt::Unchecked);
        QCOMPARE(table->item(0, Col::ColLabel)->text(), QStringLiteral("Grass"));
        QCOMPARE(st->categoryPalette(), QStringLiteral("Plotly"));
    }

    /*! The Labels tab writes showLabels, decimals, font size, color and halo; the detail controls
     *  are enabled only while labels show, and follow the style. */
    void panel_labelsGroupWritesProps()
    {
        SWMM2DMeshLayer layer(squareMesh(), QStringLiteral("labels-panel.2dm"));
        Swmm2DMeshStylePanel panel(&layer);
        QVERIFY(panel.focusSublayer(QStringLiteral("mesh.fill")));
        auto *show = child<QCheckBox>(panel, "meshFillShowLabels");
        auto *decimals = child<QSpinBox>(panel, "meshFillLabelDecimals");
        auto *fontPt = child<QSpinBox>(panel, "meshFillLabelFontPt");
        auto *color = child<ColorButton>(panel, "meshFillLabelColor");
        auto *halo = child<QCheckBox>(panel, "meshFillLabelHalo");
        QVERIFY(show && decimals && fontPt && color && halo);
        auto *st = layer.meshFillSublayer()->fillStyle();
        QVERIFY(!show->isChecked());
        QVERIFY(!decimals->isEnabled());

        show->setChecked(true);
        QVERIFY(st->showLabels());
        QVERIFY(decimals->isEnabled() && fontPt->isEnabled() && color->isEnabled() &&
                halo->isEnabled());
        decimals->setValue(4);
        QCOMPARE(st->labelDecimals(), 4);
        fontPt->setValue(12);
        QCOMPARE(st->labelFontPt(), 12);
        color->setColor(QColor(7, 8, 9));
        QCOMPARE(st->labelColor(), QColor(7, 8, 9));
        halo->setChecked(false);
        QVERIFY(!st->labelHalo());
        QCOMPARE(decimals->maximum(), 6);
        QCOMPARE(fontPt->minimum(), 6);
        // Following: an edit elsewhere shows here.
        st->setShowLabels(false);
        QVERIFY(!show->isChecked());
        QVERIFY(!decimals->isEnabled());
        st->setLabelDecimals(2);
        QCOMPARE(decimals->value(), 2);
    }

    /*! Every control of a row page carries an accessible name, as does every color button of
     *  every page (test_stylecontrols covers the Boundary Conditions page). */
    void panel_controlsHaveAccessibleNames()
    {
        SWMM2DMeshLayer layer(squareMesh(), QStringLiteral("a11y.2dm"));
        auto *tag = layer.addCellSublayer("tag");
        auto *length = layer.addEdgeSublayer("Length");
        auto *z = layer.addVertexSublayer("z");
        QVERIFY(tag && length && z);
        Swmm2DMeshStylePanel panel(&layer);
        const auto check = [&](const QString &id, std::initializer_list<const char *> names) {
            QVERIFY2(panel.focusSublayer(id), qPrintable(id));
            for (const char *name : names) {
                auto *w = child<QWidget>(panel, name);
                QVERIFY2(w, name);
                QVERIFY2(!accessibleName(w).isEmpty(), name);
            }
            for (auto *button : panel.findChildren<ColorButton *>())
                QVERIFY2(!accessibleName(button).isEmpty(), qPrintable(id));
        };
        check(QStringLiteral("mesh.fill"),
              {"meshRowVisible", "meshRowOpacity", "meshFillShow", "meshFillNoDataColor",
               "meshFillHillshadeStrength", "meshFilledContoursShow", "meshBandSmooth",
               "meshContourLinesShow", "meshFillShowLabels", "meshFillLabelDecimals",
               "meshFillLabelFontPt", "meshFillLabelColor", "meshFillLabelHalo"});
        check(tag->id(),
              {"meshFillCategoryTable", "meshFillCategoryPalette", "meshFillCategoryReset"});
        check(QStringLiteral("mesh.edges"),
              {"meshEdgeColor", "meshEdgeWidth", "meshEdgeDash", "meshEdgeWidthBy",
               "meshEdgeWidthMin", "meshEdgeWidthMax", "meshEdgeUseSlope", "meshEdgeSlopeBreak",
               "meshEdgeWideWidth", "meshEdgeWideColor"});
        check(length->id(), {"meshEdgeNoDataColor"});
        check(QStringLiteral("mesh.vertices"),
              {"meshVertexColor", "meshVertexSize", "meshVertexShape", "meshVertexOutlineColor",
               "meshVertexOutlineWidth", "meshVertexSizeBy", "meshVertexSizeMin",
               "meshVertexSizeMax"});
        check(z->id(), {"meshVertexNoDataColor"});
        check(QStringLiteral("mesh.layer"), {"meshSunAzimuth", "meshSunAltitude", "meshSunZExag",
                                             "meshSunMinLit", "meshEdgeZoom", "meshVertexZoom"});
    }
};

QTEST_MAIN(TestMeshCellStyling)
#include "test_meshcellstyling.moc"
