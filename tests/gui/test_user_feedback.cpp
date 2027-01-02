/**
 * @file      test_user_feedback.cpp
 * @brief     Tests for user feedback.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "core/preferencesmanager.h"
#include "render/selectioncasing.h"
#include "connections/basemapconnection.h"
#include "connections/basemapconnectionstore.h"
#include "layers/swmmmodellayer.h"
#include "layers/swmmresultslayer.h"
#include <openswmm/engine/openswmm_engine.h>
#include "layers/swmm2dmeshlayer.h"
#include "layers/swmm2dresultslayer.h"
#include "render/sublayers/meshedgesublayer.h"
#include "render/sublayers/meshbcsublayer.h"
#include "render/sublayers/meshfillsublayer.h"
#include "render/sublayers/meshnodesublayer.h"
#include "render/sublayers/couplednodesublayer.h"
#include "map/mapcanvas.h"
#include "map/scalebarsettings.h"
#include "map/swmmlayerqsgrenderer.h"
#include "map/swmmlayeritem.h"
#include "map/swmm2dmeshqsgrenderer.h"
#include "map/swmm2dresultsqsgrenderer.h"
#include "render/renderers/categorizedrenderer.h"
#include "render/renderers/rulebasedrenderer.h"
#include "render/markersymbollayer.h"
#include "swmmvis.h"
#include "swmmvisprojectwindow.h"
#include "ui/panels/attributetablepanel.h"
#include "ui/dialogs/stylemanagerdialog.h"
#include "ui/util/fileopendialog.h"
#include "ui/dialogs/irendererpanel.h"
#include "plot/comparisonplotmodel.h"
#include "plot/irunlayer.h"
#include "ui/dialogs/comparisonplotdialog.h"
#include "ui/dialogs/preferencesdialog.h"
#include "ui/dialogs/dialoglayoutpersistence.h"
#include "ui/dialogs/dialoglayoutwatcher.h"
#include "ui/dialogs/addbasemapdialog.h"
#include "ui/dialogs/labelstab.h"
#include "ui/dialogs/objectdefaultspage.h"
#include "ui/toolbars/mesheditingtoolbar.h"
#include "ui/models/userflagsmodel.h"
#include "ui/widgets/labelconfigeditor.h"
#include "ui/widgets/colorcelldelegate.h"
#include "ui/widgets/statssummarypanel.h"
#include "ui/dialogs/rulesymbologytab.h"
#include "ui/dialogs/statusreportdialog.h"
#include "render/rulelist.h"
#include "dialog_a11y_checks.h"
// Batch 3 (C1–C15)
#include "core/editgeometry.h"
#include "core/noderenderingprefs.h"
#include "core/swmmidentifier.h"
#include "map/mapundostack.h"
#include "map/tools/maptooladdgage.h"
#include "map/tools/maptooladdsubcatchment.h"
#include "pollutant/pollutantregistry.h"
#include "render/renderers/graduatedrenderer.h"
#include "render/rulelistio.h"
#include "ui/dialogs/pollutanteditordialog.h"
#include "ui/panels/attributedelegates.h"
#include "ui/panels/attributetablepanel.h"
#include "ui/panels/objectbrowserpanel.h"
#include "ui/panels/propertiespanel.h"
#include "ui/panels/swmmattributetablemodel.h"
#include "ui/panels/meshattributetablemodel.h"
#include "mesh/meshobjectref.h"
#include "mesh/meshcellgeom.h"
#include "ui/panels/swmmobjecttreemodel.h"
#include "ui/properties/swmmlinkpropertyadapter.h"
#include <openswmm/engine/openswmm_gages.h>
#include <openswmm/engine/openswmm_model.h>
#include <openswmm/engine/openswmm_pollutants.h>
#include <openswmm/engine/openswmm_subcatchments.h>
#include <qpropertymodel.h>
#include <QAbstractItemDelegate>
#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QRadioButton>
#include <QSignalSpy>
#include <QSpinBox>
#include <QStyleOptionViewItem>
#include <QTreeView>
#include <QPushButton>
#include <functional>
#include <QApplication>
#include <QAbstractButton>
#include <QQmlEngine>
#include <QClipboard>
#include <QDockWidget>
#include <QFile>
#include <QGraphicsScene>
#include <QGraphicsSimpleTextItem>
#include <QPainter>
#include <QMdiArea>
#include <QMenuBar>
#include <QMessageBox>
#include <QTimer>
#include <QScopeGuard>
#include <QTableView>
#include <QTabWidget>
#include <QTableWidget>
#include <algorithm>
#include <QElapsedTimer>
#include <QColorDialog>
#include <QChart>
#include <QChartView>
#include <QAction>
#include <QComboBox>
#include <QDir>
#include <QLineSeries>
#include <QLineEdit>
#include <QListWidget>
#include <QSettings>
#include <QPersistentModelIndex>
#include <QSGGeometryNode>
#include <QSGFlatColorMaterial>
#include <QSGTransformNode>
#include <QStackedWidget>
#include <QTest>
#include <QTreeWidget>
#include <memory>

using namespace openswmmvis::plot;
using namespace openswmmvis::ui;

namespace
{
class FeedbackRun : public IRunLayer
{
public:
    /** @brief Name this synthetic comparison-plot run.
     * @return The fixed label "feedback". */
    QString scenarioName() const override { return "feedback"; }
    /** @brief Identify the synthetic series units.
     * @return SI for all attributes supplied by this fixture. */
    openswmmvis::plot::UnitSystem unitSystem() const override
    {
        return openswmmvis::plot::UnitSystem::SI;
    }
    /** @brief Expose the first synthetic series timestamp.
     * @return 46023 in the plotting interface's Julian-day representation. */
    double startDateJulian() const override { return 46023; }
    /** @brief Expose the synthetic comparison run length.
     * @return Three report periods. */
    int periodCount() const override { return 3; }
    /** @brief Expose the synthetic comparison report interval.
     * @return Sixty seconds. */
    int reportStepSeconds() const override { return 60; }
    /** @brief Replace a requested plot series with three successful synthetic samples.
     * The unnamed object reference and attribute arguments are intentionally ignored; every request receives values 0, 1 and 2, one minute apart starting at Julian day 46023.
     * @param[out] out Required series object whose success flag, count, times and values are replaced. */
    void getSeriesAt(const ObjectRef &, PlotAttribute, SeriesData &out) const override
    {
        ++reads;
        out.ok = true;
        out.periodCount = 3;
        out.timesJulian = {46023, 46023 + 1. / 1440, 46023 + 2. / 1440};
        out.values = {0, 1, 2};
    }
    mutable int reads = 0; ///< Series read from this run.
};
class FeedbackRenderer : public SWMMLayerQSGRenderer
{
public:
    using SWMMLayerQSGRenderer::updatePaintNode;
};
class FeedbackMeshRenderer : public SWMM2DMeshQSGRenderer
{
public:
    using SWMM2DMeshQSGRenderer::updatePaintNode;
};
class FeedbackMeshResultsRenderer : public SWMM2DResultsQSGRenderer
{
public:
    using SWMM2DResultsQSGRenderer::updatePaintNode;
};
class FeedbackMeshSource : public IMesh2DSource
{
public:
    /** @brief Expose the synthetic mesh vertex count.
     * @return Four vertices. */
    int vertexCount() const override { return 4; }
    /** @brief Expose the synthetic mesh cell count.
     * @return Two triangles. */
    int triangleCount() const override { return 2; }
    /** @brief Expose the number of valid synthetic depth frames.
     * @return Two frames. */
    int timeCount() const override { return 2; }
    /** @brief Replace geometry outputs with a two-triangle unit square in meters.
     * @param[out] x Four vertex x coordinates: 0, 1, 0, 1 meters.
     * @param[out] y Four vertex y coordinates: 0, 0, 1, 1 meters.
     * @param[out] z Four zero bed elevations in meters.
     * @param[out] cells Two triangles using zero-based vertex indices (0,1,3) and (0,3,2).
     * @return Always true; all output vectors are replaced. */
    bool readMeshGeometry(std::vector<double> &x, std::vector<double> &y, std::vector<double> &z,
                          std::vector<std::array<int, 3>> &cells) override
    {
        x = {0, 1, 0, 1};
        y = {0, 0, 1, 1};
        z = {0, 0, 0, 0};
        cells = {{0, 1, 3}, {0, 3, 2}};
        return true;
    }
    /** @brief Read a uniform one-meter depth for both synthetic cells.
     * @param[in] t Zero-based frame index; only 0 and 1 are accepted.
     * @param[out] depths Replaced with two ones on success; unchanged for an invalid index.
     * @return True for a valid frame, false otherwise. */
    bool readDepthsAt(int t, std::vector<float> &depths) override
    {
        if (t < 0 || t >= timeCount())
            return false;
        depths = {1, 1};
        return true;
    }
    /** @brief Compute a synthetic frame timestamp without validating its index.
     * @param[in] t Frame offset in one-minute increments; arithmetic accepts indices outside the two-frame range.
     * @return January 1, 2026 at local midnight plus t times sixty seconds, using QDateTime's default time specification. */
    QDateTime simTimeAt(int t) const override
    {
        return QDateTime(QDate(2026, 1, 1), QTime()).addSecs(t * 60);
    }
    /** @brief Declare the synthetic geometry's linear unit.
     * @return A declared coordinate reference with stored units m and one meter per model unit; no CRS identifier is assigned. */
    openswmmvis::io::CoordinateReference coordinateReference() const override
    {
        openswmmvis::io::CoordinateReference ref;
        ref.metresPerModelUnit = 1;
        ref.storedUnits = "m";
        ref.declared = true;
        return ref;
    }
};
/** @brief Build two triangles on a unit square with bed z = 0.5x + 0.25y.
 * @return Independent successful mesh value containing four vertices and two cells, used to distinguish slope-driven edge widths. */
mesh::MeshResult edgeFixture()
{
    mesh::MeshResult mesh;
    for (const QPointF &point : {QPointF(0, 0), QPointF(1, 0), QPointF(0, 1), QPointF(1, 1)}) {
        mesh::MeshVertex vertex;
        vertex.xy = point;
        vertex.z = .5 * point.x() + .25 * point.y();
        mesh.vertices.append(vertex);
    }
    mesh::MeshTriangle first;
    first.v0 = 0;
    first.v1 = 1;
    first.v2 = 3;
    mesh::MeshTriangle second;
    second.v0 = 0;
    second.v1 = 3;
    second.v2 = 2;
    mesh.triangles = {first, second};
    mesh.ok = true;
    return mesh;
}
/** @brief Configure a borrowed mesh for edge-only rendering at every zoom.
 * @param[in,out] layer Marks the mesh active, disables fill/nodes/boundaries and slope-driven widths, and sets the edge zoom cutoff to zero. */
void isolateMeshEdges(SWMM2DMeshLayer &layer)
{
    layer.setActiveMesh(true);
    layer.setEdgeZoomMinCellPx(0);
    layer.meshFillSublayer()->setVisible(false);
    layer.meshNodeSublayer()->setVisible(false);
    layer.meshBcSublayer()->setVisible(false);
    layer.meshEdgeSublayer()->edgeStyle()->setUseSlopeDrivenWidth(false);
}
/** @brief Render the fixed edge-fixture viewport to a white 360-by-360 pixel image.
 * @param[in,out] scene Scene rendered through a temporary painter from scene rectangle (-0.1,-1.1,1.2,1.2); item ownership stays with the scene.
 * @return Newly allocated premultiplied ARGB image containing the rendered scene. */
QImage renderMeshEdges(QGraphicsScene &scene)
{
    QImage image(360, 360, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::white);
    QPainter painter(&image);
    scene.render(&painter, QRectF(0, 0, 360, 360), QRectF(-.1, -1.1, 1.2, 1.2));
    return image;
}
/** @brief Count exact-color pixels along the fixture's bottom-edge sampling column.
 * @param[in] image Image at least 181 pixels wide and 350 high; this helper performs no bounds validation.
 * @param[in] color Color to match exactly, including alpha.
 * @return Count at x=180 over y=310 through 349, used as an approximate stroke width in pixels. */
int bottomEdgeWidth(const QImage &image, QColor color)
{
    int pixels = 0;
    for (int y = 310; y < 350; ++y)
        if (image.pixelColor(180, y) == color)
            ++pixels;
    return pixels;
}
/** Mesh renderer root child order (workplans/MESH_STYLE_ROWS_2026-12-03.md, Phase 4): the cell
 *  rows' fills container, the edge rows container, boundary walls, then one pass per non-Wall
 *  boundary condition type (the first is Normal Flow), the cell rows' contours container, the
 *  vertex rows container, coupled markers, coupled cell fill / outline, groundwater markers,
 *  the selection passes and the cell label container. */
constexpr int kCellsUnderPass = 0;
constexpr int kEdgeRowsPass = 1;
constexpr int kFirstBcPass = 3;
/** @brief Borrow the child at a position of a node's child list.
 * @param[in] parent Nullable node; ownership is retained by its tree.
 * @param[in] index Zero-based child position; negative values select the first child. */
QSGNode *childAt(QSGNode *parent, int index)
{
    QSGNode *node = parent ? parent->firstChild() : nullptr;
    while (node && index-- > 0)
        node = node->nextSibling();
    return node;
}
/** @brief Borrow a direct geometry child by render-pass position.
 * @param[in] root Nullable scene-graph root; ownership is retained by its tree.
 * @param[in] index Zero-based child position; negative values select the first child.
 * @return Borrowed geometry node, or nullptr for a missing root/child or a nongeometry child. */
QSGGeometryNode *meshEdgePass(QSGNode *root, int index)
{
    QSGNode *node = childAt(root, index);
    return node && node->type() == QSGNode::GeometryNodeType ? static_cast<QSGGeometryNode *>(node)
                                                             : nullptr;
}
/** @brief Borrow a geometry node of one mesh style row: child \p childIndex of the row group at
 *  \p rowIndex inside the root's container at \p containerIndex (a cell row's group holds tri,
 *  isoband; an edge row's group holds thin, wide, colored). */
QSGGeometryNode *rowPass(QSGNode *root, int containerIndex, int rowIndex, int childIndex)
{
    QSGNode *node = childAt(childAt(childAt(root, containerIndex), rowIndex), childIndex);
    return node && node->type() == QSGNode::GeometryNodeType ? static_cast<QSGGeometryNode *>(node)
                                                             : nullptr;
}
/** @brief Find the first populated flat-color geometry node in depth-first tree order.
 * @param[in] root Nullable borrowed tree; geometry nodes are expected to hold non-null geometry.
 * @return Borrowed matching node, including root itself, or nullptr when none exists. */
QSGGeometryNode *populatedFlatNode(QSGNode *root)
{
    if (!root)
        return nullptr;
    if (root->type() == QSGNode::GeometryNodeType) {
        auto *node = static_cast<QSGGeometryNode *>(root);
        if (node->geometry()->vertexCount() > 0 &&
            dynamic_cast<QSGFlatColorMaterial *>(node->material()))
            return node;
    }
    for (auto *child = root->firstChild(); child; child = child->nextSibling())
        if (auto *node = populatedFlatNode(child))
            return node;
    return nullptr;
}
/** @brief Measure the first stroke quad's transformed transverse vector length.
 * @param[in] root Required transform node when node has at least six vertices; its matrix converts the vector to viewport units.
 * @param[in] node Nullable geometry node using Point2D vertex layout and non-null geometry.
 * @return Length between vertices 0 and 2 after transformation, or zero when node is absent or has fewer than six vertices. */
qreal meshStrokeWidth(QSGTransformNode *root, QSGGeometryNode *node)
{
    if (!node || node->geometry()->vertexCount() < 6)
        return 0;
    const auto *points = node->geometry()->vertexDataAsPoint2D();
    return root->matrix()
        .mapVector(QVector3D(points[0].x - points[2].x, points[0].y - points[2].y, 0))
        .length();
}
/** @brief Recursively search colored-point geometry for an exact RGBA vertex match.
 * @param[in] root Nullable borrowed scene tree; geometry nodes must contain geometry.
 * @param[in] color Exact byte color to find.
 * @return True when any compatible vertex matches, false for null or unmatched trees. */
bool hasVertexColor(QSGNode *root, QColor color)
{
    if (!root)
        return false;
    if (root->type() == QSGNode::GeometryNodeType) {
        auto *geometry = static_cast<QSGGeometryNode *>(root)->geometry();
        if (geometry->sizeOfVertex() == sizeof(QSGGeometry::ColoredPoint2D)) {
            const auto *vertices = geometry->vertexDataAsColoredPoint2D();
            for (int i = 0; i < geometry->vertexCount(); ++i)
                if (vertices[i].r == color.red() && vertices[i].g == color.green() &&
                    vertices[i].b == color.blue() && vertices[i].a == color.alpha())
                    return true;
        }
    }
    for (QSGNode *child = root->firstChild(); child; child = child->nextSibling())
        if (hasVertexColor(child, color))
            return true;
    return false;
}
/** @brief Resolve a retained user-feedback artifact relative to the fixture directory.
 * @param[in] name Relative artifact name appended below workplans/artifacts/user_feedback; not sanitized or created.
 * @return Absolute joined path rooted three levels above SWMMVIS_GUI_TEST_DATA. */
QString artifactPath(const QString &name)
{
    return QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA"))
        .absoluteFilePath("../../../workplans/artifacts/user_feedback/" + name);
}
/** @brief Locate the staged user-feedback network model.
 * @return artifactPath("model.inp"), created by initTestCase. */
QString fixture()
{
    return artifactPath("model.inp");
}
/** @brief Resolve a retained mesh-edge rendering artifact path.
 * @param[in] name Relative filename appended below workplans/artifacts/mesh-edge-rendering; not sanitized or created.
 * @return Absolute joined path rooted three levels above SWMMVIS_GUI_TEST_DATA. */
QString meshEdgeArtifact(const QString &name)
{
    return QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA"))
        .absoluteFilePath("../../../workplans/artifacts/mesh-edge-rendering/" + name);
}
// Batch 3 helpers -------------------------------------------------------------
/** @brief Resolve a repository example model relative to the configured fixture directory.
 * @param[in] rel Path appended below examples without sanitization or existence checks.
 * @return Absolute joined path rooted three levels above SWMMVIS_GUI_TEST_DATA. */
/** @brief Write the A-18 two-tone selection model: one junction, outfall, conduit,
 *  subcatchment and rain gage.
 * @return artifactPath("selection_two_tone.inp"), rewritten on every call; empty if it cannot
 *   be written. */
QString twoToneModel()
{
    const QString path = artifactPath("selection_two_tone.inp");
    {
        QFile model(path);
        if (!model.open(QIODevice::WriteOnly | QIODevice::Truncate))
            return {};
        model.write("[TITLE]\nA-18 two-tone selection\n\n[OPTIONS]\nFLOW_UNITS CFS\n"
                    "INFILTRATION HORTON\nFLOW_ROUTING KINWAVE\nSTART_DATE 01/01/2026\n"
                    "START_TIME 00:00:00\nEND_DATE 01/01/2026\nEND_TIME 01:00:00\n\n"
                    "[RAINGAGES]\nRG1 INTENSITY 0:15 1.0 TIMESERIES TS1\n\n"
                    "[SUBCATCHMENTS]\nS1 RG1 J1 1.0 25 500 0.5 0\n\n"
                    "[SUBAREAS]\nS1 0.01 0.1 0.05 0.05 25 OUTLET\n\n"
                    "[INFILTRATION]\nS1 3.0 0.5 4 7 0\n\n"
                    "[JUNCTIONS]\nJ1 100 10 0 0 0\n\n[OUTFALLS]\nO1 95 FREE NO\n\n"
                    "[CONDUITS]\nC1 J1 O1 100 0.013 0 0 0 0\n\n"
                    "[XSECTIONS]\nC1 CIRCULAR 1 0 0 0 1\n\n"
                    "[TIMESERIES]\nTS1 0:00 0.5\nTS1 1:00 0.0\n\n"
                    "[COORDINATES]\nJ1 20 20\nO1 80 80\n\n"
                    "[POLYGONS]\nS1 5 30\nS1 15 30\nS1 15 45\nS1 5 45\n\n"
                    "[SYMBOLS]\nRG1 40 60\n");
    }
    return path;
}
QString examplePath(const QString &rel)
{
    return QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA"))
        .absoluteFilePath("../../../examples/" + rel);
}
/** @brief Resolve a manual tutorial model relative to the fixture directory.
 * @param[in] name Filename/path appended below docs/manual/tutorials/models without validation.
 * @return Absolute joined path rooted three levels above SWMMVIS_GUI_TEST_DATA. */
QString tutorialModelPath(const QString &name)
{
    return QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA"))
        .absoluteFilePath("../../../docs/manual/tutorials/models/" + name);
}
// Context menus block inside QMenu::exec(): pick the named action from the
// next popup, recording every action text it offered when asked.
/** @brief Schedule selection of an exact-text action from the next popup menu.
 * @param[in] text Copied action text to activate with Return; closes a found menu when no action matches.
 * @param[out] seen Optional borrowed list receiving nonseparator action labels; must outlive the queued callbacks.
 * @param[in] attempts Additional 25-millisecond retries when no popup exists; zero still schedules one attempt.
 * Requires a running GUI event loop; does not signal when polling expires. */
void pickMenuAction(const QString &text, QStringList *seen = nullptr, int attempts = 80)
{
    QTimer::singleShot(25, [text, seen, attempts] {
        auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        if (!menu) {
            if (attempts > 0)
                pickMenuAction(text, seen, attempts - 1);
            return;
        }
        for (QAction *action : menu->actions()) {
            if (seen && !action->isSeparator())
                seen->append(action->text());
        }
        for (QAction *action : menu->actions()) {
            if (action->text() != text)
                continue;
            menu->setActiveAction(action);
            QTest::keyClick(menu, Qt::Key_Return);
            return;
        }
        menu->close();
    });
}
/** @brief Schedule closing the next active message box while a modal call runs.
 * @param[in] attempts Additional 25-millisecond retries if no message box exists; zero still schedules one attempt.
 * Requires the GUI event loop and silently stops after exhausting retries. */
void closeNextMessageBox(int attempts = 80)
{
    QTimer::singleShot(25, [attempts] {
        if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
            box->close();
            return;
        }
        if (attempts > 0)
            closeNextMessageBox(attempts - 1);
    });
}
/** @brief Find the first accepted column-zero model index in depth-first row order.
 * @param[in] model Required borrowed model queried synchronously; it must remain stable during traversal.
 * @param[in] accept Callable predicate evaluated before visiting each row's children; must be callable.
 * @param[in] parent Starting parent index, or invalid for top-level rows.
 * @return First accepted index, or an invalid index when no row matches. */
QModelIndex findRow(QAbstractItemModel *model,
                    const std::function<bool(const QModelIndex &)> &accept,
                    const QModelIndex &parent = {})
{
    for (int r = 0; r < model->rowCount(parent); ++r) {
        const QModelIndex idx = model->index(r, 0, parent);
        if (accept(idx))
            return idx;
        if (model->hasChildren(idx)) {
            const QModelIndex found = findRow(model, accept, idx);
            if (found.isValid())
                return found;
        }
    }
    return {};
}
/** @brief Find a network category header by its tree-model roles.
 * @param[in] model Required borrowed object-browser model traversed recursively.
 * @param[in] cat Network category to match among nonleaf SectionNetwork rows.
 * @return First matching header index, or invalid when absent. */
QModelIndex categoryRow(QAbstractItemModel *model, SWMMModelLayer::Category cat)
{
    return findRow(model, [cat](const QModelIndex &idx) {
        return !idx.data(SWMMObjectTreeModel::RoleIsLeaf).toBool() &&
               idx.data(SWMMObjectTreeModel::RoleSection).toInt() ==
                   SWMMObjectTreeModel::SectionNetwork &&
               idx.data(SWMMObjectTreeModel::RoleCategory).toInt() == int(cat);
    });
}
}

class TestUserFeedback : public QObject
{
    Q_OBJECT
private slots:
    /** @brief Isolate feedback-test settings, register canvas QML types and stage a model with coordinates and full node/link reporting.
     * Clears the selected settings namespace and writes the retained model fixture; subsequent slots share this fixture and settings state. */
    void initTestCase()
    {
        QCoreApplication::setOrganizationName("openswmm-feedback-test");
        QCoreApplication::setApplicationName("batch-feedback");
        QSettings().clear();
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
        qmlRegisterType<SWMMLayerQSGRenderer>("OpenSWMM", 1, 0, "SWMMLayerQSGRenderer");
        qmlRegisterType<SWMM2DMeshQSGRenderer>("OpenSWMM", 1, 0, "SWMM2DMeshQSGRenderer");
        qmlRegisterType<SWMM2DResultsQSGRenderer>("OpenSWMM", 1, 0, "SWMM2DResultsQSGRenderer");
        QFile original(
            QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA")).filePath("userflags_fixture.inp"));
        QVERIFY(original.open(QIODevice::ReadOnly));
        QVERIFY(QDir().mkpath(QFileInfo(fixture()).absolutePath()));
        QFile model(fixture());
        QVERIFY(model.open(QIODevice::WriteOnly));
        QVERIFY(model.write(
                    original.readAll() +
                    "\n[COORDINATES]\nJ1 20 20\nO1 80 80\n[REPORT]\nNODES ALL\nLINKS ALL\n") > 0);
    }
    /** @brief Verify one hundred hide/show toggles retain the same persistent series-tree item and restore the visible chart line. */
    void rapidSeriesToggleKeepsItemAndRestoresLine()
    {
        ComparisonPlotDialog dialog;
        RunSource source;
        source.layer = std::make_shared<FeedbackRun>();
        source.label = "feedback";
        const int run = dialog.model()->addRunSource(source);
        SeriesSpec spec;
        spec.runIndex = run;
        spec.objectRef = ObjectRef::forNode("J1");
        spec.attribute = PlotAttribute::NodeDepth;
        dialog.model()->addSeries(spec);
        auto *tree = dialog.findChild<QTreeWidget *>();
        QVERIFY(tree);
        auto *item = tree->topLevelItem(0)->child(0);
        QVERIFY(item);
        const QPersistentModelIndex index = tree->indexFromItem(item);
        for (int i = 0; i < 100; ++i) {
            item->setCheckState(0, Qt::Unchecked);
            QVERIFY(index.isValid());
            QCOMPARE(tree->topLevelItem(0)->child(0), item);
            QVERIFY(!dialog.model()->spec(0).style.showLine);
            item->setCheckState(0, Qt::Checked);
            QVERIFY(dialog.model()->spec(0).style.showLine);
        }
        auto *chart = dialog.findChild<QChartView *>()->chart();
        QVERIFY(chart);
        QVERIFY(chart->series().first()->isVisible());
    }
    /** @brief Verify Remove Run in the series tree's menu drops the run and its series and rebuilds
     * the charts from the whole removal, never from a half-removed model (issue #27). */
    void removeRunFromTheSeriesTree()
    {
        ComparisonPlotDialog dialog;
        dialog.resize(900, 600);
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        auto removed = std::make_shared<FeedbackRun>();
        auto kept = std::make_shared<FeedbackRun>();
        for (const auto &layer : {removed, kept}) {
            RunSource source;
            source.layer = layer;
            source.label = layer == removed ? "removed" : "kept";
            const int run = dialog.model()->addRunSource(source);
            for (const char *node : {"J1", "O1"}) {
                SeriesSpec spec;
                spec.runIndex = run;
                spec.objectRef = ObjectRef::forNode(node);
                spec.attribute = PlotAttribute::NodeDepth;
                dialog.model()->addSeries(spec);
            }
        }
        auto *tree = dialog.findChild<QTreeWidget *>("seriesTree");
        QVERIFY(tree);
        QTreeWidgetItem *runItem = nullptr;
        for (int i = 0; i < tree->topLevelItemCount() && !runItem; ++i)
            if (tree->topLevelItem(i)->data(0, Qt::UserRole).toInt() == 0 &&
                tree->topLevelItem(i)->data(0, Qt::UserRole + 1).toInt() < 0)
                runItem = tree->topLevelItem(i);
        QVERIFY(runItem);
        auto *stats = dialog.findChild<StatsSummaryPanel *>();
        QVERIFY(stats);
        auto *statsTabs = stats->findChild<QTabWidget *>();
        QVERIFY(statsTabs);
        const auto statsRows = [statsTabs] { // the one row's table: a series a line
            auto *table = qobject_cast<QTableWidget *>(statsTabs->widget(0));
            return statsTabs->count() == 1 && table ? table->rowCount() : -1;
        };
        QCOMPARE(statsRows(), 4);

        removed->reads = 0;
        QStringList offered;
        pickMenuAction("Remove Run", &offered);
        emit tree->customContextMenuRequested(tree->visualItemRect(runItem).center());
        QVERIFY2(offered.contains("Remove Run"), qPrintable(offered.join(", ")));
        QCOMPARE(dialog.model()->runSourceCount(), 1);
        QCOMPARE(dialog.model()->seriesCount(), 2);
        for (int i = 0; i < 2; ++i)
            QCOMPARE(dialog.model()->spec(i).runIndex, 0);
        QCOMPARE(dialog.model()->runSource(0).layer, std::shared_ptr<IRunLayer>(kept));
        // A rebuild while the model was half way through the removal read the kept run's series
        // from the removed run, which their shifted run index then named, and rows that still held
        // the removed series.
        QCOMPARE(removed->reads, 0);
        QVERIFY(kept->reads > 0);
        QCOMPARE(tree->topLevelItemCount(), 1);
        QCOMPARE(tree->topLevelItem(0)->childCount(), 2);
        QCOMPARE(statsRows(), 2); // the statistics follow the removal too
    }
    /** @brief C-7 (2026-12-24): one added series
     *  rebuilds the statistics once, and the tables
     *  it replaces leave the tabs at once, so adds
     *  made without a return to the event loop do
     *  not slow each later add. */
    void anAddedSeriesRebuildsTheStatisticsOnce()
    {
        ComparisonPlotModel model;
        StatsSummaryPanel panel;
        panel.setModel(&model);
        auto layer = std::make_shared<FeedbackRun>();
        RunSource source;
        source.layer = layer;
        source.label = "run";
        const int run = model.addRunSource(source);
        auto *tabs = panel.findChild<QTabWidget *>();
        QVERIFY(tabs);
        const char *nodes[] = {"J1", "J2", "O1"};
        for (int n = 1; n <= 3; ++n) {
            SeriesSpec spec;
            spec.runIndex = run;
            spec.objectRef = ObjectRef::forNode(nodes[n - 1]);
            spec.attribute = PlotAttribute::NodeDepth;
            layer->reads = 0;
            model.addSeries(spec);
            QCOMPARE(layer->reads, n); // each series read once
            QCOMPARE(tabs->count(), 1);
            // the replaced tables are gone from the tabs
            QCOMPARE(tabs->findChildren<QTableWidget *>().size(), 1);
        }
    }
    /** @brief Verify an explicit Keyboard preferences category overrides a previously persisted Canvas & CRS layout selection.
     * Installs a dialog-layout event watcher temporarily and removes it after both dialogs close. */
    void explicitPreferencesCategorySurvivesLayoutRestore()
    {
        DialogLayoutWatcher watcher;
        qApp->installEventFilter(&watcher);
        {
            PreferencesDialog dialog;
            dialog.openAtCategory("Canvas & CRS");
            dialog.show();
            QCoreApplication::processEvents();
            dialog.hide();
        }
        PreferencesDialog dialog;
        dialog.openAtCategory("Keyboard");
        dialog.show();
        QCoreApplication::processEvents();
        auto *list = dialog.findChild<QListWidget *>("categories");
        QVERIFY(list);
        QCOMPARE(list->currentItem()->text(), QString("Keyboard"));
        dialog.hide();
        qApp->removeEventFilter(&watcher);
    }
    /** @brief Verify mesh vertex and edge selection actions expose nonempty menu text. */
    void meshActionsHaveMenuLabels()
    {
        MeshEditingToolbar toolbar("Mesh");
        QVERIFY(!toolbar.findChild<QAction *>("actionMeshSelectVertex")->text().isEmpty());
        QVERIFY(!toolbar.findChild<QAction *>("actionMeshSelectEdge")->text().isEmpty());
    }
    /** @brief Verify saving a built-in XYZ basemap does not duplicate its name among the Add Basemap dialog choices. */
    void savedBuiltinBasemapAppearsOnce()
    {
        BasemapConnectionStore::instance()->saveXYZ(XYZConnection::builtins().first(), {});
        AddBasemapDialog dialog;
        const QString name = XYZConnection::builtins().first().name;
        int count = 0;
        for (auto *combo : dialog.findChildren<QComboBox *>())
            for (int i = 0; i < combo->count(); ++i)
                if (combo->itemText(i) == name)
                    ++count;
        QCOMPARE(count, 1);
    }
    /** @brief Review E-22: no Add Basemap "Edit" button is offered (their slots did nothing). */
    void addBasemapOffersNoInertEditButton()
    {
        AddBasemapDialog dialog;
        for (auto *button : dialog.findChildren<QPushButton *>())
            if (button->text() == QStringLiteral("Edit"))
                QVERIFY2(button->isHidden(), "an Add Basemap Edit button is still shown");
    }
    /** @brief Review A-04: icon-only buttons in these widgets expose an accessible Name, not only a tooltip. */
    void iconOnlyButtonsAreNamed()
    {
        LabelConfigEditor labels;
        swmmvis_test::assertIconButtonsNamed(&labels);
        if (QTest::currentTestFailed())
            return;

        OpenSWMM::Render::RuleList rules;
        openswmmvis::ui::RuleSymbologyTab ruleTab(&rules);
        swmmvis_test::assertIconButtonsNamed(&ruleTab);
        if (QTest::currentTestFailed())
            return;

        // A readable report: a missing one would raise a blocking warning box.
        QDir out(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")));
        out.cdUp();
        out.cdUp();
        const QString dir = out.filePath(QStringLiteral("output/gui_review_2026-11-12/a11y"));
        QVERIFY(QDir().mkpath(dir));
        const QString rpt = dir + QStringLiteral("/minimal.rpt");
        QFile file(rpt);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
        file.write("  EPA STORM WATER MANAGEMENT MODEL\n");
        file.close();
        openswmmvis::ui::StatusReportDialog report(rpt);
        swmmvis_test::assertIconButtonsNamed(&report);
    }
    /** @brief Verify the shared labels editor propagates an emitted expression-config change to its model layer. */
    void labelsTabExposesSharedExpressionEditor()
    {
        SWMMModelLayer layer("");
        LabelsTab tab(&layer);
        auto *editor = tab.findChild<LabelConfigEditor *>();
        QVERIFY(editor);
        auto cfg = layer.labelConfig();
        cfg.enabled = true;
        cfg.expression = "{name}: {maxDepth} m";
        editor->setConfig(cfg);
        QVERIFY(QMetaObject::invokeMethod(editor, "configChanged", Qt::DirectConnection,
                                          Q_ARG(OpenSWMM::Render::LabelConfig, cfg)));
        QCOMPARE(layer.labelConfig().expression, cfg.expression);
    }
    /** @brief Verify applying a changed object-defaults unit-set choice persists when the page is reconstructed. */
    void objectDefaultsRemembersEditingUnitSet()
    {
        auto *prefs = PreferencesManager::instance();
        ObjectDefaultsPage page;
        page.loadFrom(prefs);
        auto *combo = page.findChild<QComboBox *>();
        QVERIFY(combo);
        const int target = 1 - combo->currentIndex();
        combo->setCurrentIndex(target);
        page.applyTo(prefs);
        ObjectDefaultsPage reopened;
        reopened.loadFrom(prefs);
        QCOMPARE(reopened.findChild<QComboBox *>()->currentIndex(), target);
    }
    /** @brief Verify global conduit width updates inherited styles while preserving a customized layer size.
     * Restores the original global pen with a scope guard. */
    void globalConduitPenUpdatesInheritedLayerStyle()
    {
        auto *prefs = PreferencesManager::instance();
        QPen original = prefs->linkPen("conduit");
        const auto restore = qScopeGuard([&] { prefs->setLinkPen("conduit", original); });
        SWMMModelLayer inherited("");
        SWMMModelLayer customized("");
        auto symbol = customized.conduitSymbol();
        symbol.size = 7;
        customized.setConduitSymbol(symbol);
        QPen next = original;
        next.setWidthF(original.widthF() + 2);
        prefs->setLinkPen("conduit", next);
        QCOMPARE(inherited.conduitSymbol().size, next.widthF());
        QCOMPARE(customized.conduitSymbol().size, 7.);
        prefs->setLinkPen("conduit", original);
    }
    /** @brief Verify a user-flag edit updates feature identification, edit revision and categorized-renderer color.
     * Uses PRIORITY values -5 and 8 to distinguish the old red and new green symbols. */
    void userFlagsAreThemeableAndChangesInvalidate()
    {
        SWMMModelLayer layer(fixture());
        QList<QString> warnings, errors;
        QVERIFY(layer.loadModel(warnings, errors));
        bool found = false;
        for (const auto &field : layer.availableAttributes(SWMMModelLayer::CatJunctions))
            if (field.name == "uf:PRIORITY")
                found = true;
        QVERIFY(found);
        QCOMPARE(layer.identifyByName("J1").value("uf:PRIORITY").toInt(), -5);
        auto *flags = layer.ensureUserFlagsModel();
        QVERIFY(flags);
        const auto revision = layer.editRevision();
        auto renderer = std::make_unique<OpenSWMM::Render::CategorizedRenderer>();
        renderer->setClassifyAttribute("uf:PRIORITY");
        OpenSWMM::Render::MarkerSymbolLayerSpec marker;
        marker.fillColor = Qt::red;
        OpenSWMM::Render::SymbolStyle red;
        red.layers.append(marker.toSymbolLayer());
        marker.fillColor = Qt::green;
        OpenSWMM::Render::SymbolStyle green;
        green.layers.append(marker.toSymbolLayer());
        renderer->addCategory({"-5", "Old", red});
        renderer->addCategory({"8", "New", green});
        layer.setKindRenderer(SWMMModelLayer::CatJunctions, std::move(renderer));
        QCOMPARE(layer.featureColor(SWMMModelLayer::CatJunctions, 0), QColor(Qt::red));
        QVERIFY(flags->setValue("NODE", "J1", "PRIORITY", "8"));
        QVERIFY(layer.editRevision() > revision);
        QCOMPARE(layer.identifyByName("J1").value("uf:PRIORITY").toInt(), 8);
        QCoreApplication::processEvents();
        QCOMPARE(layer.featureColor(SWMMModelLayer::CatJunctions, 0), QColor(Qt::green));
    }
    /** @brief Verify categorized renderer field selection stores and refreshes the canonical uf:PRIORITY key. */
    void categorizedPickerUsesUserFlagKey()
    {
        SWMMModelLayer layer(fixture());
        QList<QString> warnings, errors;
        QVERIFY(layer.loadModel(warnings, errors));
        layer.setKindRenderer(SWMMModelLayer::CatJunctions,
                              std::make_unique<OpenSWMM::Render::CategorizedRenderer>());
        const auto context = RendererPanelContext::resolve(&layer, SWMMModelLayer::CatJunctions);
        const auto *entry = RendererPanelRegistry::instance().find("categorized");
        QVERIFY(entry);
        std::unique_ptr<IRendererPanel> panel(entry->factory(context, nullptr));
        QVERIFY(panel);
        QComboBox *picker = nullptr;
        for (auto *combo : panel->findChildren<QComboBox *>())
            if (combo->findData("uf:PRIORITY") >= 0) {
                picker = combo;
                break;
            }
        QVERIFY(picker);
        picker->setCurrentIndex(picker->findData("uf:PRIORITY"));
        auto *renderer = dynamic_cast<OpenSWMM::Render::CategorizedRenderer *>(
            layer.kindRenderer(SWMMModelLayer::CatJunctions));
        QVERIFY(renderer);
        QCOMPARE(renderer->classifyAttribute(), QString("uf:PRIORITY"));
        panel->refreshFromModel();
        QCOMPARE(picker->currentData().toString(), QString("uf:PRIORITY"));
    }
    /** @brief Verify label field choices retain maxDepth across field refresh and preserve a typed legacy field key. */
    void fieldPickersStoreCanonicalKeys()
    {
        SWMMModelLayer layer(fixture());
        QList<QString> warnings, errors;
        QVERIFY(layer.loadModel(warnings, errors));
        LabelsTab tab(&layer);
        auto *editor = tab.findChild<LabelConfigEditor *>();
        QVERIFY(editor);
        QComboBox *field = nullptr;
        for (auto *combo : editor->findChildren<QComboBox *>())
            if (combo->findData("maxDepth") >= 0) {
                field = combo;
                break;
            }
        QVERIFY(field);
        field->setCurrentIndex(field->findData("maxDepth"));
        QCOMPARE(layer.labelConfig().fieldName, QString("maxDepth"));
        editor->setAvailableFields(layer.availableAttributes(SWMMModelLayer::CatJunctions));
        QCOMPARE(editor->config().fieldName, QString("maxDepth"));
        field->setEditText("legacy_field");
        QCOMPARE(editor->config().fieldName, QString("legacy_field"));
    }
    /** @brief Run the fixture and verify result labels render depth, head and an expression containing feet units.
     * Populates/refreshes a temporary scene, checks visible text and depopulates it before teardown. */
    void resultsLabelsUseFieldAndExpression()
    {
        const QString out = artifactPath("run.out");
        const QString rpt = artifactPath("run.rpt");
        QCOMPARE(swmm_engine_run(fixture().toUtf8(), rpt.toUtf8(), out.toUtf8(), nullptr), SWMM_OK);
        SWMMModelLayer model(fixture());
        QList<QString> warnings, errors;
        QVERIFY(model.loadModel(warnings, errors));
        SWMMResultsLayer results(out, &model);
        QVERIFY(results.openResults(warnings, errors));
        QGraphicsScene scene;
        auto config = results.labelConfig();
        config.enabled = true;
        config.fieldName = "depth";
        results.setLabelConfig(config);
        results.populateScene(&scene, MapExtent(0, 0, 100, 100), model.srs());
        /** @brief Collect visible simple-text labels from the captured scene.
         * Returns: an independent QStringList of visible QGraphicsSimpleTextItem text in scene iteration order; does not own or change scene items. */
        const auto texts = [&] {
            QStringList labels;
            for (auto *item : scene.items())
                if (auto *label = dynamic_cast<QGraphicsSimpleTextItem *>(item))
                    if (label->isVisible())
                        labels.append(label->text());
            return labels;
        };
        QVERIFY2(texts().contains("0"),
                 qPrintable(QString("Labels: [%1]; scene items: %2; visible: %3")
                                .arg(texts().join(", "))
                                .arg(scene.items().size())
                                .arg(results.isVisible())));
        QVERIFY(!texts().contains("J1"));
        config.fieldName = "head";
        results.setLabelConfig(config);
        results.refreshScene(&scene, MapExtent(0, 0, 100, 100), model.srs());
        QVERIFY(texts().contains("100"));
        config.expression = "{name}: {head} ft";
        results.setLabelConfig(config);
        results.refreshScene(&scene, MapExtent(0, 0, 100, 100), model.srs());
        QVERIFY(texts().contains("J1: 100 ft"));
        results.depopulateScene(&scene);
    }
    /** @brief Verify the preferred model folder overrides model-open history while vector imports keep their fallback.
     * Clears the project-open preference after checking the fallback behavior. */
    void preferredFolderOverridesOnlyModelHistory()
    {
        auto *prefs = PreferencesManager::instance();
        const QString preferred = QDir::current().absolutePath();
        const QString fallback = QDir::tempPath();
        prefs->setProjectOpenDirectory(preferred);
        QCOMPARE(FileOpenDialog::startDirectory("models", fallback), preferred);
        QCOMPARE(FileOpenDialog::startDirectory("vector", fallback), fallback);
        prefs->setProjectOpenDirectory({});
        QCOMPARE(FileOpenDialog::startDirectory("models", fallback), fallback);
    }
    /** @brief Verify nice scale-bar distances and labels round in feet, miles and meters, including zero distance. */
    void scaleBarUsesRoundDisplayUnits()
    {
        ScaleBarSettings settings;
        settings.setUnits(ScaleBarSettings::Feet);
        QCOMPARE(settings.niceMetres(400), 1000 * .3048);
        QCOMPARE(settings.formatLabel(settings.niceMetres(400)), QString("1000 ft"));
        settings.setUnits(ScaleBarSettings::Miles);
        QCOMPARE(settings.niceMetres(4000), 2 * 1609.344);
        QCOMPARE(settings.formatLabel(settings.niceMetres(4000)), QString("2.00 mi"));
        QCOMPARE(settings.niceMetres(4000, true), 2000.);
        settings.setUnits(ScaleBarSettings::Meters);
        QCOMPARE(settings.niceMetres(4000), 2000.);
        QCOMPARE(settings.niceMetres(0), 0.);
    }
    /** @brief Verify a label scale limit produces the same image as disabled labels.
     * Renders to an 800-by-600 buffer and retains visible/hidden PNGs after comparing their pixels. */
    void sceneBufferRenderingHonorsLabelScale()
    {
        MapCanvas canvas;
        canvas.resize(800, 600);
        canvas.setExtent(MapExtent(0, 0, 100, 100), false);
        SWMMModelLayer layer(fixture());
        QList<QString> warnings, errors;
        QVERIFY(layer.loadModel(warnings, errors));
        QGraphicsScene scene(&canvas);
        scene.addItem(new SWMMLayerItem(&layer));
        auto config = layer.labelConfig();
        config.enabled = true;
        config.haloEnabled = false;
        config.color = QColor(231, 17, 109);
        config.fontSizePt = 14;
        /** @brief Render the captured label scene to a white 800-by-600 premultiplied ARGB image.
         * Returns: an independent image using scene viewport (0,-100,100,100); the live layer configuration determines label visibility. */
        const auto render = [&] {
            QImage image(800, 600, QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::white);
            QPainter painter(&image);
            scene.render(&painter, QRectF(0, 0, 800, 600), QRectF(0, -100, 100, 100));
            return image;
        };
        layer.setLabelConfig(config);
        const QImage visible = render();
        const double scale = canvas.scaleDenominator();
        QVERIFY(scale > 0);
        config.maxScale = scale * 2;
        layer.setLabelConfig(config);
        const QImage hidden = render();
        QVERIFY(visible != hidden);
        config.enabled = false;
        layer.setLabelConfig(config);
        QCOMPARE(render(), hidden);
        QVERIFY(visible.save(artifactPath("labels-visible.png")));
        QVERIFY(hidden.save(artifactPath("labels-hidden.png")));
    }
    /** @brief Verify Copy targets the last focused floating attribute table through menu focus changes.
     * Checks TSV clipboard content, later map focus, and hidden-table exclusion; detaches the borrowed project before destroying its table panel. */
    void menuCopyUsesFloatingTableFocus()
    {
        SWMMVis window;
        window.resize(1000, 700);
        window.show();
        SWMMModelLayer layer(fixture());
        QList<QString> warnings, errors;
        QVERIFY(layer.loadModel(warnings, errors));
        auto *dock = new QDockWidget("Copy regression", &window);
        auto *panel = new AttributeTablePanel(dock);
        dock->setWidget(panel);
        auto detach = qScopeGuard([panel] { panel->setProject(nullptr, nullptr); });
        panel->setProject(&layer, nullptr);
        window.addDockWidget(Qt::BottomDockWidgetArea, dock);
        dock->setFloating(true);
        dock->show();
        dock->activateWindow();
        auto *table = panel->findChild<QTableView *>();
        QVERIFY(table);
        table->setFocus();
        QTRY_COMPARE(QApplication::focusWidget(), table);
        const QString expected = panel->selectionAsTsv();
        QVERIFY(!expected.isEmpty());
        auto *restoredMapFocus = new QLineEdit(&window);
        restoredMapFocus->show();
        window.activateWindow();
        restoredMapFocus->setFocus(Qt::ActiveWindowFocusReason);
        QCoreApplication::processEvents();
        window.menuBar()->setFocusPolicy(Qt::StrongFocus);
        window.menuBar()->setFocus();
        QGuiApplication::clipboard()->setText("sentinel");
        QVERIFY(QMetaObject::invokeMethod(&window, "onCopyActiveView", Qt::DirectConnection));
        QCOMPARE(QGuiApplication::clipboard()->text(), expected);
        QTest::mouseClick(restoredMapFocus, Qt::LeftButton);
        QGuiApplication::clipboard()->setText("map target");
        QVERIFY(QMetaObject::invokeMethod(&window, "onCopyActiveView", Qt::DirectConnection));
        QCOMPARE(QGuiApplication::clipboard()->text(), QString("map target"));
        dock->activateWindow();
        table->setFocus();
        QTRY_COMPARE(QApplication::focusWidget(), table);
        dock->hide();
        window.activateWindow();
        restoredMapFocus->setFocus(Qt::ActiveWindowFocusReason);
        window.menuBar()->setFocus();
        QGuiApplication::clipboard()->setText("closed table");
        QVERIFY(QMetaObject::invokeMethod(&window, "onCopyActiveView", Qt::DirectConnection));
        QCOMPARE(QGuiApplication::clipboard()->text(), QString("closed table"));
    }
    /** @brief Verify output/delimited import actions enable only with an open project and closing one project activates the survivor.
     * A ten-millisecond timer dismisses discard prompts; both projects are closed before checking the final disabled state. */
    void importsRequireProjectAndClosingActivatesSurvivor()
    {
        SWMMVis window;
        window.resize(1000, 700);
        window.show();
        QTimer discard;
        discard.setInterval(10);
        connect(&discard, &QTimer::timeout, &window, [] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
                if (auto *button = box->button(QMessageBox::Discard))
                    button->click();
        });
        discard.start();
        auto *import = window.findChild<QAction *>("actionAddSWMMOutput");
        QVERIFY(import);
        QVERIFY(!import->isEnabled());
        auto *delimited = window.findChild<QAction *>("actionAddDelimeteredData");
        QVERIFY(delimited);
        QVERIFY(!delimited->isEnabled());
        QVERIFY(QMetaObject::invokeMethod(&window, "onNewProject", Qt::DirectConnection));
        auto projects = window.findChildren<SWMMVisProjectWindow *>();
        QCOMPARE(projects.size(), 1);
        QPointer<SWMMVisProjectWindow> first = projects.first();
        QTRY_VERIFY(first->modelLayer()->engine());
        QVERIFY(import->isEnabled());
        QVERIFY(delimited->isEnabled());
        QVERIFY(QMetaObject::invokeMethod(&window, "onNewProject", Qt::DirectConnection));
        projects = window.findChildren<SWMMVisProjectWindow *>();
        QCOMPARE(projects.size(), 2);
        auto *second = projects[0] == first ? projects[1] : projects[0];
        QTRY_VERIFY(second->modelLayer()->engine());
        second->setHasChanges(false);
        second->close();
        auto *mdi = window.findChild<QMdiArea *>();
        QVERIFY(mdi);
        QTRY_COMPARE(mdi->activeSubWindow(), static_cast<QMdiSubWindow *>(first));
        first->setHasChanges(false);
        first->close();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QTRY_VERIFY(!import->isEnabled());
        QVERIFY(!delimited->isEnabled());
    }
    /** @brief Verify the nonmodal style manager can switch layers, survive deletion of the former layer and remain visible with no target. */
    void styleManagerCanRetargetAndSurviveLayerDeletion()
    {
        auto *first = new SWMMModelLayer("");
        SWMMModelLayer second("");
        StyleManagerDialog dialog(first);
        dialog.show();
        QVERIFY(!dialog.isModal());
        dialog.setLayer(&second);
        delete first;
        dialog.setLayer(nullptr);
        QVERIFY(dialog.isVisible());
        dialog.hide();
    }
    /** @brief Verify scene-graph junction geometry contains the configured outline RGBA and removes it when outline width becomes zero. */
    void qsgNodesHonorOutlineColor()
    {
        MapCanvas canvas;
        canvas.resize(800, 600);
        auto *layer = new SWMMModelLayer(fixture());
        QList<QString> warnings, errors;
        QVERIFY(layer->loadModel(warnings, errors));
        canvas.addLayer(layer, false);
        layer->setGlRenderingEnabled(true);
        auto symbol = layer->junctionSymbol();
        symbol.outlineColor = QColor(231, 17, 109);
        symbol.outlineWidth = 3;
        layer->setJunctionSymbol(symbol);
        FeedbackRenderer renderer;
        renderer.setWidth(800);
        renderer.setHeight(600);
        renderer.setLayer(layer);
        renderer.setMapExtent(canvas.extent());
        std::unique_ptr<QSGNode> root(renderer.updatePaintNode(nullptr, nullptr));
        QVERIFY(root);
        QVERIFY(hasVertexColor(root.get(), symbol.outlineColor));
        symbol.outlineWidth = 0;
        layer->setJunctionSymbol(symbol);
        root.reset(renderer.updatePaintNode(root.release(), nullptr));
        QVERIFY(!hasVertexColor(root.get(), symbol.outlineColor));
    }
    /** @brief A-18: a selection draws in two tones in both rebuild paths. A contrasting casing sits
     *  just under each selection overlay (link halo, subcatchment edge, gage glyph) and rings the
     *  selected node glyph; nothing of it is drawn while nothing is selected. */
    void qsgSelectionDrawsTwoTone()
    {
        QCOMPARE(OpenSWMM::Render::selectionCasingColor(QColor(255, 255, 0)), QColor(0x1D, 0x1D, 0x1F));
        QCOMPARE(OpenSWMM::Render::selectionCasingColor(QColor(0, 184, 217)), QColor(0x1D, 0x1D, 0x1F));
        QCOMPARE(OpenSWMM::Render::selectionCasingColor(QColor(0, 0, 128)), QColor(Qt::white));

        const QString path = twoToneModel();
        QVERIFY(!path.isEmpty());
        MapCanvas canvas;
        canvas.resize(800, 600);
        auto *layer = new SWMMModelLayer(path);
        QList<QString> warnings, errors;
        QVERIFY2(layer->loadModel(warnings, errors), qPrintable(errors.join("; ")));
        canvas.addLayer(layer, false);
        layer->setGlRenderingEnabled(true);
        FeedbackRenderer renderer;
        renderer.setWidth(800);
        renderer.setHeight(600);
        renderer.setLayer(layer);
        renderer.setMapExtent(canvas.extent());

        const QColor casing(0x1D, 0x1D, 0x1F); // default selection colors are yellow
        // Flat-color overlays in draw order: (color, vertex count).
        const auto flatNodes = [](QSGNode *root) {
            QList<QPair<QColor, int>> out;
            for (QSGNode *c = root->firstChild(); c; c = c->nextSibling()) {
                if (c->type() != QSGNode::GeometryNodeType)
                    continue;
                auto *g = static_cast<QSGGeometryNode *>(c);
                if (auto *flat = dynamic_cast<QSGFlatColorMaterial *>(g->material()))
                    out.append({flat->color(), g->geometry()->vertexCount()});
            }
            return out;
        };
        // Every drawn casing must sit directly under a drawn selection overlay.
        const auto casingsUnderSelection = [&](QSGNode *root) {
            const auto nodes = flatNodes(root);
            int casings = 0;
            for (int i = 0; i < nodes.size(); ++i) {
                if (nodes[i].first != casing || nodes[i].second == 0)
                    continue;
                if (i + 1 >= nodes.size() || nodes[i + 1].second == 0 ||
                    nodes[i + 1].first == casing)
                    return -1;
                ++casings;
            }
            return casings;
        };

        std::unique_ptr<QSGNode> root(renderer.updatePaintNode(nullptr, nullptr));
        QVERIFY(root);
        QCOMPARE(casingsUnderSelection(root.get()), 0);
        QVERIFY(!hasVertexColor(root.get(), casing));

        // Selection-only rebuild.
        layer->setSelectedElementNames({"C1", "J1", "S1", "RG1"});
        root.reset(renderer.updatePaintNode(root.release(), nullptr));
        QCOMPARE(casingsUnderSelection(root.get()), 3); // link halo, subcatchment edge, gage
        QVERIFY(hasVertexColor(root.get(), casing));    // selected node glyph ring

        // Full rebuild with the selection in place.
        renderer.forceRebuild();
        root.reset(renderer.updatePaintNode(root.release(), nullptr));
        QCOMPARE(casingsUnderSelection(root.get()), 3);
        QVERIFY(hasVertexColor(root.get(), casing));

        // Cleared again: no casing left behind.
        layer->setSelectedElementNames({});
        root.reset(renderer.updatePaintNode(root.release(), nullptr));
        QCOMPARE(casingsUnderSelection(root.get()), 0);
        QVERIFY(!hasVertexColor(root.get(), casing));
    }

    /** @brief A-18: the painter path draws the same two tones. Rendering the model with a
     *  selection adds casing-tone pixels around the selected link, subcatchment, node and gage;
     *  clearing the selection removes them again. */
    void cpuSelectionDrawsTwoTone()
    {
        MapCanvas canvas;
        canvas.resize(800, 600);
        canvas.setExtent(MapExtent(0, 0, 100, 100), false);
        const QString path = twoToneModel();
        QVERIFY(!path.isEmpty());
        SWMMModelLayer layer(path);
        QList<QString> warnings, errors;
        QVERIFY2(layer.loadModel(warnings, errors), qPrintable(errors.join("; ")));
        QGraphicsScene scene(&canvas);
        scene.addItem(new SWMMLayerItem(&layer));
        const auto render = [&] {
            QImage image(800, 600, QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::white);
            QPainter painter(&image);
            scene.render(&painter, QRectF(0, 0, 800, 600), QRectF(0, -100, 100, 100));
            return image;
        };
        const QColor casing(0x1D, 0x1D, 0x1F);
        const auto casingPixels = [&](const QImage &image) {
            int n = 0;
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x) {
                    const QColor c = image.pixelColor(x, y);
                    if (std::abs(c.red() - casing.red()) + std::abs(c.green() - casing.green()) +
                            std::abs(c.blue() - casing.blue()) < 24)
                        ++n;
                }
            return n;
        };
        const int before = casingPixels(render());
        layer.setSelectedElementNames({"C1", "J1", "S1", "RG1"});
        const QImage selected = render();
        const int during = casingPixels(selected);
        QVERIFY(selected.save(artifactPath("selection-two-tone-cpu.png")));
        QVERIFY2(during > before + 200,
                 qPrintable(QStringLiteral("casing pixels %1 -> %2").arg(before).arg(during)));
        layer.setSelectedElementNames({});
        QCOMPARE(casingPixels(render()), before);
    }

    /** @brief A-18 timing, opt-in (set SWMMVIS_SELECTION_PERF to a label such as "before" or
     *  "after"): median updatePaintNode time on Bellinge for a full rebuild with nothing selected,
     *  a full rebuild with every object selected, and a selection-only rebuild selecting every
     *  object. Results go to tests/output/gui_review_2026-11-13/a18_perf/<label>.txt. */
    void selectionRenderTiming()
    {
        const QString label = qEnvironmentVariable("SWMMVIS_SELECTION_PERF");
        if (label.isEmpty())
            QSKIP("set SWMMVIS_SELECTION_PERF=<label> to time selection rendering");
        MapCanvas canvas;
        canvas.resize(1600, 1000);
        auto *layer = new SWMMModelLayer(examplePath("bellinge_2d/BellingeSWMM_v021_nopervious.inp"));
        QList<QString> warnings, errors;
        QVERIFY2(layer->loadModel(warnings, errors), qPrintable(errors.join("; ")));
        canvas.addLayer(layer, false);
        canvas.zoomToFullExtent();
        layer->setGlRenderingEnabled(true);
        FeedbackRenderer renderer;
        renderer.setWidth(1600);
        renderer.setHeight(1000);
        renderer.setLayer(layer);
        renderer.setMapExtent(canvas.extent());
        QStringList all;
        int objects = 0;
        for (auto cat : {SWMMModelLayer::CatJunctions, SWMMModelLayer::CatOutfalls,
                         SWMMModelLayer::CatStorage, SWMMModelLayer::CatDividers,
                         SWMMModelLayer::CatConduits, SWMMModelLayer::CatPumps,
                         SWMMModelLayer::CatOrifices, SWMMModelLayer::CatWeirs,
                         SWMMModelLayer::CatOutlets, SWMMModelLayer::CatSubcatchments,
                         SWMMModelLayer::CatRainGages})
            for (int i = 0; i < layer->categoryCount(cat); ++i, ++objects)
                all << layer->objectNameAt(cat, i);
        std::unique_ptr<QSGNode> root(renderer.updatePaintNode(nullptr, nullptr));
        const auto median = [](QList<double> v) {
            std::sort(v.begin(), v.end());
            return v[v.size() / 2];
        };
        constexpr int kRuns = 21;
        QElapsedTimer timer;
        QList<double> fullNone, fullAll, selectAll;
        for (int r = 0; r < kRuns; ++r) {
            renderer.forceRebuild();
            timer.start();
            root.reset(renderer.updatePaintNode(root.release(), nullptr));
            fullNone << timer.nsecsElapsed() / 1e6;
        }
        layer->setSelectedElementNames(all);
        for (int r = 0; r < kRuns; ++r) {
            renderer.forceRebuild();
            timer.start();
            root.reset(renderer.updatePaintNode(root.release(), nullptr));
            fullAll << timer.nsecsElapsed() / 1e6;
        }
        for (int r = 0; r < kRuns; ++r) {
            layer->setSelectedElementNames({});
            root.reset(renderer.updatePaintNode(root.release(), nullptr));
            layer->setSelectedElementNames(all);
            timer.start();
            root.reset(renderer.updatePaintNode(root.release(), nullptr));
            selectAll << timer.nsecsElapsed() / 1e6;
        }
        const QString dir = QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA"))
                                .absoluteFilePath("../../output/gui_review_2026-11-13/a18_perf");
        QVERIFY(QDir().mkpath(dir));
        QFile out(dir + "/" + label + ".txt");
        QVERIFY(out.open(QIODevice::WriteOnly | QIODevice::Truncate));
        const QString text =
            QStringLiteral("objects %1, runs %2, median ms\nfull rebuild, nothing selected: %3\n"
                           "full rebuild, everything selected: %4\n"
                           "selection-only rebuild, select everything: %5\n")
                .arg(objects)
                .arg(kRuns)
                .arg(median(fullNone), 0, 'f', 2)
                .arg(median(fullAll), 0, 'f', 2)
                .arg(median(selectAll), 0, 'f', 2);
        out.write(text.toUtf8());
        qInfo().noquote() << text;
    }

    /** @brief Register active and inactive mesh edge rendering for the CPU scene path. */
    void cpuMeshEdgesApplyLiveColorAndWidth_data()
    {
        QTest::addColumn<bool>("active");
        QTest::newRow("active") << true;
        QTest::newRow("inactive") << false;
    }
    /** @brief Verify live CPU edge color/width changes produce four- and eight-pixel strokes within one pixel tolerance.
     * Checks both active states and retains red/blue PNGs before depopulating the scene. */
    void cpuMeshEdgesApplyLiveColorAndWidth()
    {
        QFETCH(bool, active);
        SWMM2DMeshLayer layer(edgeFixture(), {});
        isolateMeshEdges(layer);
        layer.setActiveMesh(active);
        QGraphicsScene scene;
        layer.populateScene(&scene, layer.extent(), nullptr);
        auto *style = layer.meshEdgeSublayer()->edgeStyle();
        const QColor red(220, 20, 30), blue(20, 60, 220);
        style->setColor(red);
        style->setLineWidthPx(4);
        const QImage first = renderMeshEdges(scene);
        QVERIFY(QDir().mkpath(QFileInfo(meshEdgeArtifact("red-4px.png")).absolutePath()));
        QVERIFY(
            first.save(meshEdgeArtifact(active ? "active-red-4px.png" : "inactive-red-4px.png")));
        QVERIFY(qAbs(bottomEdgeWidth(first, red) - 4) <= 1);
        style->setColor(blue);
        style->setLineWidthPx(8);
        const QImage second = renderMeshEdges(scene);
        QVERIFY(second.save(
            meshEdgeArtifact(active ? "active-blue-8px.png" : "inactive-blue-8px.png")));
        QVERIFY(qAbs(bottomEdgeWidth(second, blue) - 8) <= 1);
        QVERIFY(first != second);
        layer.depopulateScene(&scene);
    }
    /** @brief Verify CPU edge rendering switches between slope-driven wide strokes, thin strokes and visible wall colors.
     * Checks measured widths within one pixel and restores thin rendering when wall display is disabled. */
    void cpuMeshSlopeAndWallStylesApplyLive()
    {
        SWMM2DMeshLayer layer(edgeFixture(), {});
        isolateMeshEdges(layer);
        QGraphicsScene scene;
        layer.populateScene(&scene, layer.extent(), nullptr);
        auto *style = layer.meshEdgeSublayer()->edgeStyle();
        const QColor thin(20, 60, 220), wide(240, 110, 20), wall(30, 180, 60);
        style->setColor(thin);
        style->setLineWidthPx(4);
        style->setWideColor(wide);
        style->setWideWidthPx(8);
        style->setSlopeBreak(.7);
        style->setUseSlopeDrivenWidth(true);
        const QImage slope = renderMeshEdges(scene);
        QVERIFY(slope.save(meshEdgeArtifact("slope-wide-8px.png")));
        QVERIFY(qAbs(bottomEdgeWidth(slope, wide) - 8) <= 1);
        style->setUseSlopeDrivenWidth(false);
        QVERIFY(qAbs(bottomEdgeWidth(renderMeshEdges(scene), thin) - 4) <= 1);
        layer.meshBcSublayer()->setVisible(true);
        layer.meshBcSublayer()->bcStyle()->setWallColor(wall);
        QVERIFY(qAbs(bottomEdgeWidth(renderMeshEdges(scene), wall) - 4) <= 1);
        layer.meshBcSublayer()->bcStyle()->setWallVisible(false);
        QVERIFY(qAbs(bottomEdgeWidth(renderMeshEdges(scene), thin) - 4) <= 1);
        layer.depopulateScene(&scene);
    }
    void propertiesBoundaryApplyUpdatesRenderedEdges_data()
    {
        QTest::addColumn<bool>("quad");
        QTest::addColumn<bool>("pendingSelection");
        QTest::newRow("triangles-selected") << false << false;
        QTest::newRow("triangles-selection-pending") << false << true;
        QTest::newRow("quad-selected") << true << false;
        QTest::newRow("quad-selection-pending") << true << true;
    }

    void propertiesBoundaryApplyUpdatesRenderedEdges()
    {
        QFETCH(bool, quad);
        QFETCH(bool, pendingSelection);
        auto mesh = edgeFixture();
        if (quad) mesh.triangles = {{0, 1, 3, 2}};
        SWMM2DMeshLayer layer(mesh, "boundary-render.inp");
        isolateMeshEdges(layer);
        layer.meshBcSublayer()->setVisible(true);
        mesh::MeshEdgeBC existing;
        existing.type = mesh::MeshBCTypes::Type::NormalFlow;
        existing.slope = .01;
        QVERIFY(layer.applyMeshEdgeBC(0, 2, existing));
        MapCanvas canvas;
        canvas.addLayer(&layer, false);
        PropertiesPanel panel;
        const QList<SWMMObjectRef> refs{
            mesh::MeshObjectRef::edge(layer.sourcePath(), 0, 0),
            mesh::MeshObjectRef::edge(layer.sourcePath(), quad ? 0 : 1, quad ? 1 : 0)};
        const QSet<int> selection{mesh::edgeSlot(0, 0),
                                  mesh::edgeSlot(quad ? 0 : 1, quad ? 1 : 0)};
        panel.showMeshSelection(&canvas, refs);
        auto *tree = panel.findChild<QTreeView *>();
        QVERIFY(tree);
        const auto field = [tree](const QString &label) {
            auto *model = tree->model();
            for (int g = 0; g < model->rowCount(); ++g) {
                const auto group = model->index(g, 0);
                for (int r = 0; r < model->rowCount(group); ++r)
                    if (model->index(r, 0, group).data().toString() == label)
                        return model->index(r, 1, group);
            }
            return QModelIndex();
        };
        if (!pendingSelection) layer.setHighlightedEdges(selection);
        QCoreApplication::processEvents(); // settle the original legend before warming the cache
        FeedbackMeshRenderer renderer;
        renderer.setWidth(360);
        renderer.setHeight(360);
        renderer.setLayer(&layer);
        renderer.setMapExtent(MapExtent(-.1, -.1, 1.1, 1.1));
        std::unique_ptr<QSGTransformNode> root(
            static_cast<QSGTransformNode *>(renderer.updatePaintNode(nullptr, nullptr)));
        QCOMPARE(meshEdgePass(root.get(), kFirstBcPass)->geometry()->vertexCount(), 6);
        if (pendingSelection) layer.setHighlightedEdges(selection);
        QVERIFY(tree->model()->setData(field("BC Type"), int(mesh::MeshBCTypes::Type::NormalFlow)));
        QVERIFY(tree->model()->setData(field("Friction Slope"), .007));
        QVERIFY(!panel.findChild<QPushButton *>("meshAggregateApply"));
        for (int slot : selection) {
            QCOMPARE(layer.edgeBCs()[slot].type, mesh::MeshBCTypes::Type::NormalFlow);
            QCOMPARE(layer.edgeBCs()[slot].slope, .007);
        }
        root.reset(static_cast<QSGTransformNode *>(renderer.updatePaintNode(root.release(), nullptr)));
        QCOMPARE(meshEdgePass(root.get(), kFirstBcPass)->geometry()->vertexCount(), 18);
        layer.setHighlightedEdges({});
        canvas.undoStack()->undo();
        canvas.undoStack()->undo();
        root.reset(static_cast<QSGTransformNode *>(renderer.updatePaintNode(root.release(), nullptr)));
        QCOMPARE(meshEdgePass(root.get(), kFirstBcPass)->geometry()->vertexCount(), 6);
        layer.setHighlightedEdges(selection);
        canvas.undoStack()->redo();
        canvas.undoStack()->redo();
        root.reset(static_cast<QSGTransformNode *>(renderer.updatePaintNode(root.release(), nullptr)));
        QCOMPARE(meshEdgePass(root.get(), kFirstBcPass)->geometry()->vertexCount(), 18);
    }

    void meshAttributesRenderWithPendingSelection()
    {
        auto mesh = edgeFixture();
        for (auto &cell : mesh.triangles) cell.mannings = .02;
        SWMM2DMeshLayer layer(mesh, "attribute-render.inp");
        layer.setActiveMesh(true);
        layer.coupledNodeSublayer()->setVisible(true);
        auto *style = layer.meshFillSublayer()->fillStyle();
        style->setColorByAttributeKey("mannings");
        style->setHillshadeStrength(0);
        auto scheme = style->scheme();
        scheme.setUseCustomRange(true);
        scheme.setRangeMin(.01);
        scheme.setRangeMax(.1);
        style->setScheme(scheme);
        QCoreApplication::processEvents();
        FeedbackMeshRenderer renderer;
        renderer.setWidth(360);
        renderer.setHeight(360);
        renderer.setLayer(&layer);
        renderer.setMapExtent(MapExtent(-.1, -.1, 1.1, 1.1));
        std::unique_ptr<QSGTransformNode> root(
            static_cast<QSGTransformNode *>(renderer.updatePaintNode(nullptr, nullptr)));
        const auto color = [&root] {
            const auto &v = rowPass(root.get(), kCellsUnderPass, 0, 0)
                                ->geometry()
                                ->vertexDataAsColoredPoint2D()[0];
            return QColor(v.r, v.g, v.b, v.a);
        };
        const auto before = color();
        layer.setHighlightedTriangles({0});
        QVERIFY(layer.applyMeshTriangleMannings(0, .09));
        root.reset(static_cast<QSGTransformNode *>(renderer.updatePaintNode(root.release(), nullptr)));
        QVERIFY(color() != before);
        // Vertex coupling uses attributeChanged without a per-cell revision. The coupled
        // markers follow the six BC passes, the contours container and the vertex rows container.
        constexpr int coupledPass =
            kFirstBcPass + OpenSWMM::Render::MeshBcStyle::kBcTypeCount - 1 + 2;
        QCOMPARE(meshEdgePass(root.get(), coupledPass)->geometry()->vertexCount(), 0);
        layer.setHighlightedVertices({0});
        QVERIFY(layer.applyMeshVertexCoupledNode(0, "J1"));
        root.reset(static_cast<QSGTransformNode *>(renderer.updatePaintNode(root.release(), nullptr)));
        // One marker in the vertex style's default Circle shape: an octagon, six triangles.
        QCOMPARE(meshEdgePass(root.get(), coupledPass)->geometry()->vertexCount(), 18);
        layer.setHighlightedVertices({});
        QVERIFY(layer.applyMeshVertexCoupledNode(0, {}));
        root.reset(static_cast<QSGTransformNode *>(renderer.updatePaintNode(root.release(), nullptr)));
        QCOMPARE(meshEdgePass(root.get(), coupledPass)->geometry()->vertexCount(), 0);
    }

    /** @brief Register active/inactive mesh scene-graph rendering at 360 and 720 pixel view sizes. */
    void gpuMeshEdgesApplyLiveColorAndPixelWidth_data()
    {
        QTest::addColumn<bool>("active");
        QTest::addColumn<int>("viewSize");
        QTest::newRow("active-360") << true << 360;
        QTest::newRow("active-720") << true << 720;
        QTest::newRow("inactive-360") << false << 360;
        QTest::newRow("inactive-720") << false << 720;
    }
    /** @brief Verify scene-graph edge materials and transformed widths update with style and simultaneous selection changes.
     * Checks four/eight/twelve-pixel strokes and ensures changing a detached layer no longer increments renderer content revision. */
    void gpuMeshEdgesApplyLiveColorAndPixelWidth()
    {
        QFETCH(bool, active);
        QFETCH(int, viewSize);
        SWMM2DMeshLayer layer(edgeFixture(), {});
        isolateMeshEdges(layer);
        layer.setActiveMesh(active);
        FeedbackMeshRenderer renderer;
        renderer.setWidth(viewSize);
        renderer.setHeight(viewSize);
        renderer.setLayer(&layer);
        renderer.setMapExtent(MapExtent(-.1, -.1, 1.1, 1.1));
        auto *style = layer.meshEdgeSublayer()->edgeStyle();
        const QColor red(220, 20, 30), blue(20, 60, 220);
        style->setColor(red);
        style->setLineWidthPx(4);
        std::unique_ptr<QSGTransformNode> root(
            static_cast<QSGTransformNode *>(renderer.updatePaintNode(nullptr, nullptr)));
        auto *thin = rowPass(root.get(), kEdgeRowsPass, 0, 0);
        QVERIFY(thin);
        QCOMPARE(static_cast<QSGFlatColorMaterial *>(thin->material())->color(), red);
        QVERIFY(qAbs(meshStrokeWidth(root.get(), thin) - 4) < .01);
        style->setColor(blue);
        style->setLineWidthPx(8);
        root.reset(
            static_cast<QSGTransformNode *>(renderer.updatePaintNode(root.release(), nullptr)));
        thin = rowPass(root.get(), kEdgeRowsPass, 0, 0);
        QVERIFY(thin);
        QCOMPARE(static_cast<QSGFlatColorMaterial *>(thin->material())->color(), blue);
        QVERIFY(qAbs(meshStrokeWidth(root.get(), thin) - 8) < .01);
        style->setUseSlopeDrivenWidth(true);
        style->setSlopeBreak(.7);
        style->setWideWidthPx(12);
        style->setWideColor(red);
        // A simultaneous selection edit must not swallow the style update.
        layer.setHighlightedEdges({0});
        root.reset(
            static_cast<QSGTransformNode *>(renderer.updatePaintNode(root.release(), nullptr)));
        auto *wide = rowPass(root.get(), kEdgeRowsPass, 0, 1);
        QVERIFY(wide);
        QCOMPARE(static_cast<QSGFlatColorMaterial *>(wide->material())->color(), red);
        QVERIFY(qAbs(meshStrokeWidth(root.get(), wide) - 12) < .01);
        renderer.setLayer(nullptr);
        const auto detachedRevision = renderer.contentRevision();
        style->setColor(blue);
        QCOMPARE(renderer.contentRevision(), detachedRevision);
    }
    /** @brief Verify inherited normal-flow boundary preferences update CPU strokes and scene-graph materials/widths.
     * Checks customized boundary styles resist later global changes, restores original preferences and depopulates the scene. */
    void meshBoundaryPreferencesApplyLiveColorAndWidth()
    {
        auto *prefs = PreferencesManager::instance();
        const QColor oldColor = prefs->meshBcColor(1);
        const double oldWidth = prefs->meshBcWidthPx(1);
        const auto restore = qScopeGuard([&] {
            prefs->setMeshBcColor(1, oldColor);
            prefs->setMeshBcWidthPx(1, oldWidth);
        });
        SWMM2DMeshLayer layer(edgeFixture(), {});
        isolateMeshEdges(layer);
        layer.setActiveMesh(false);
        mesh::MeshEdgeBC bc;
        bc.type = mesh::MeshBCTypes::Type::NormalFlow;
        bc.slope = .01;
        QVERIFY(layer.applyMeshEdgeBC(0, 2, bc));
        layer.meshBcSublayer()->setVisible(true);
        auto *style = layer.meshBcSublayer()->bcStyle();
        style->setWallVisible(false);
        QGraphicsScene scene;
        layer.populateScene(&scene, layer.extent(), nullptr);
        FeedbackMeshRenderer renderer;
        renderer.setWidth(360);
        renderer.setHeight(360);
        renderer.setLayer(&layer);
        renderer.setMapExtent(MapExtent(-.1, -.1, 1.1, 1.1));
        const QColor purple(160, 30, 190);
        prefs->setMeshBcColor(1, purple);
        prefs->setMeshBcWidthPx(1, 6);
        QCOMPARE(style->bcColorForType(1), purple);
        QCOMPARE(style->bcWidthForType(1), 6.);
        QVERIFY(qAbs(bottomEdgeWidth(renderMeshEdges(scene), purple) - 6) <= 1);
        std::unique_ptr<QSGTransformNode> root(
            static_cast<QSGTransformNode *>(renderer.updatePaintNode(nullptr, nullptr)));
        auto *normal = meshEdgePass(root.get(), kFirstBcPass);
        QVERIFY(normal);
        QCOMPARE(static_cast<QSGFlatColorMaterial *>(normal->material())->color(), purple);
        QVERIFY(qAbs(meshStrokeWidth(root.get(), normal) - 6) < .01);
        const QColor orange(240, 110, 20);
        style->setCustomized(true);
        style->setBcColor(1, orange);
        style->setBcWidth(1, 12);
        QVERIFY(qAbs(bottomEdgeWidth(renderMeshEdges(scene), orange) - 12) <= 1);
        root.reset(
            static_cast<QSGTransformNode *>(renderer.updatePaintNode(root.release(), nullptr)));
        normal = meshEdgePass(root.get(), kFirstBcPass);
        QVERIFY(normal);
        QCOMPARE(static_cast<QSGFlatColorMaterial *>(normal->material())->color(), orange);
        QVERIFY(qAbs(meshStrokeWidth(root.get(), normal) - 12) < .01);
        prefs->setMeshBcColor(1, purple);
        prefs->setMeshBcWidthPx(1, 2);
        QCOMPARE(style->bcColorForType(1), orange);
        QCOMPARE(style->bcWidthForType(1), 12.);
        layer.depopulateScene(&scene);
    }
    /** @brief Register mesh-results edge updates accompanied by either selection or a new time frame. */
    void meshResultsEdgesUpdateDuringSelectionAndAnimation_data()
    {
        QTest::addColumn<bool>("animate");
        QTest::newRow("selection") << false;
        QTest::newRow("animation") << true;
    }
    /** @brief Verify synthetic results edge style changes reach CPU and scene-graph rendering during selection or animation.
     * Checks four/eight-pixel widths, retained geometry/material updates and detached-renderer revision stability. */
    void meshResultsEdgesUpdateDuringSelectionAndAnimation()
    {
        QFETCH(bool, animate);
        SWMM2DResultsLayer layer;
        layer.setSource(std::make_unique<FeedbackMeshSource>());
        layer.setCurrentTimeIndex(0);
        for (auto *sub : layer.sublayers())
            sub->setVisible(false);
        layer.meshEdgeSublayer()->setVisible(true);
        auto *style = layer.meshEdgeSublayer()->edgeStyle();
        const QColor red(220, 20, 30), blue(20, 60, 220);
        style->setColor(red);
        style->setLineWidthPx(4);
        QGraphicsScene scene;
        layer.populateScene(&scene, layer.extent(), nullptr);
        QVERIFY(qAbs(bottomEdgeWidth(renderMeshEdges(scene), red) - 4) <= 1);
        FeedbackMeshResultsRenderer renderer;
        renderer.setWidth(360);
        renderer.setHeight(360);
        renderer.setLayer(&layer);
        renderer.setMapExtent(MapExtent(-.1, -.1, 1.1, 1.1));
        std::unique_ptr<QSGTransformNode> root(
            static_cast<QSGTransformNode *>(renderer.updatePaintNode(nullptr, nullptr)));
        auto *edge = populatedFlatNode(root.get());
        QVERIFY(edge);
        QCOMPARE(static_cast<QSGFlatColorMaterial *>(edge->material())->color(), red);
        QVERIFY(qAbs(meshStrokeWidth(root.get(), edge) - 4) < .01);
        style->setColor(blue);
        style->setLineWidthPx(8);
        QVERIFY(qAbs(bottomEdgeWidth(renderMeshEdges(scene), blue) - 8) <= 1);
        if (animate)
            layer.setCurrentTimeIndex(1);
        else
            layer.highlightCells({0});
        root.reset(
            static_cast<QSGTransformNode *>(renderer.updatePaintNode(root.release(), nullptr)));
        QCOMPARE(static_cast<QSGFlatColorMaterial *>(edge->material())->color(), blue);
        QVERIFY(qAbs(meshStrokeWidth(root.get(), edge) - 8) < .01);
        renderer.setLayer(nullptr);
        const auto detachedRevision = renderer.contentRevision();
        style->setColor(red);
        QCOMPARE(renderer.contentRevision(), detachedRevision);
        layer.depopulateScene(&scene);
    }

    // ── Batch 3 — USER_FEEDBACK_BATCH3_2026-10-15 (C1–C15) ──────────────────
    /** @brief Verify loading the rule list used by Style Manager Apply updates model-layer renderer type and requests repaint.
     * Retains the graduated rule JSON and checks the layer keeps the same rule-list object. */
    void styleManagerApplyReachesModelLayer()
    { // C1
        SWMMModelLayer layer(fixture());
        QList<QString> warnings, errors;
        QVERIFY(layer.loadModel(warnings, errors));
        auto graduated = std::make_unique<OpenSWMM::Render::GraduatedRenderer>();
        graduated->setClassifyAttribute("length");
        layer.setKindRenderer(SWMMModelLayer::CatConduits, std::move(graduated));
        const QString path = artifactPath("batch3/conduits_graduated.swmm-rule.json");
        QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath()));
        QVERIFY(OpenSWMM::Render::RuleListIO::save(layer.ruleList(), path).ok);
        layer.resetKindRendererToDefaults(SWMMModelLayer::CatConduits);
        QCOMPARE(layer.kindRenderer(SWMMModelLayer::CatConduits)->rendererId(), QString("single"));
        auto *list = layer.ruleList();
        QSignalSpy repaint(&layer, &SWMMModelLayer::repaintRequested);
        QVERIFY(
            OpenSWMM::Render::RuleListIO::load(path, list).ok); // what Style Manager → Apply does
        QCOMPARE(layer.kindRenderer(SWMMModelLayer::CatConduits)->rendererId(),
                 QString("graduated"));
        QVERIFY(repaint.count() > 0);
        QCOMPARE(layer.ruleList(), list); // the applied list is kept, not rebuilt over
    }
    /** @brief Run the fixture and verify applying a retained results rule list restores the categorized conduit renderer. */
    void styleManagerApplyReachesResultsLayer()
    { // C1
        const QString out = artifactPath("run.out"), rpt = artifactPath("run.rpt");
        QCOMPARE(swmm_engine_run(fixture().toUtf8(), rpt.toUtf8(), out.toUtf8(), nullptr), SWMM_OK);
        SWMMModelLayer model(fixture());
        QList<QString> warnings, errors;
        QVERIFY(model.loadModel(warnings, errors));
        SWMMResultsLayer results(out, &model);
        QVERIFY(results.openResults(warnings, errors));
        auto categorized = std::make_unique<OpenSWMM::Render::CategorizedRenderer>();
        categorized->setClassifyAttribute("flow");
        results.setKindRenderer(SWMMModelLayer::CatConduits, std::move(categorized));
        const QString path = artifactPath("batch3/results_conduits.swmm-rule.json");
        QVERIFY(OpenSWMM::Render::RuleListIO::save(results.ruleList(), path).ok);
        results.resetKindRendererToDefaults(SWMMModelLayer::CatConduits);
        QVERIFY(results.kindRenderer(SWMMModelLayer::CatConduits)->rendererId() !=
                QString("categorized"));
        QVERIFY(OpenSWMM::Render::RuleListIO::load(path, results.ruleList()).ok);
        QCOMPARE(results.kindRenderer(SWMMModelLayer::CatConduits)->rendererId(),
                 QString("categorized"));
    }
    /** @brief A-05: the categorized and rule-based color columns carry each swatch's color as accessible text. */
    void rendererColourColumnsExposeAccessibleText()
    {
        SWMMModelLayer layer(fixture());
        QList<QString> warnings, errors;
        QVERIFY(layer.loadModel(warnings, errors));
        // Pick red in the panel's color dialog: the swatch's text must follow the pick.
        const auto pickRedInFirstRow = [this](IRendererPanel *panel) {
            auto *view = panel->findChild<QTableView *>();
            if (!view)
                return false;
            panel->resize(480, 360);
            panel->show();
            if (!QTest::qWaitForWindowExposed(panel))
                return false;
            QTimer poll;
            connect(&poll, &QTimer::timeout, this, [] {
                if (auto *picker = qobject_cast<QColorDialog *>(QApplication::activeModalWidget())) {
                    picker->setCurrentColor(QColor(Qt::red));
                    picker->accept();
                }
            });
            poll.start(10);
            const QPoint centre = view->visualRect(view->model()->index(0, 2)).center();
            // The view hands a double click to the delegate only after a press on the cell.
            QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, centre);
            QTest::mouseDClick(view->viewport(), Qt::LeftButton, {}, centre);
            QTest::mouseRelease(view->viewport(), Qt::LeftButton, {}, centre);
            return QTest::qWaitFor([view] {
                return view->model()->index(0, 2).data(Qt::AccessibleTextRole).toString() ==
                       QStringLiteral("Color #ff0000");
            }, 3000);
        };
        const auto colourColumnReadable = [](IRendererPanel *panel) {
            auto *view = panel->findChild<QTableView *>();
            if (!view || !view->model() || view->model()->rowCount() < 2)
                return false;
            for (int r = 0; r < view->model()->rowCount(); ++r) {
                const QModelIndex cell = view->model()->index(r, 2);
                const QColor c = cell.data(Qt::BackgroundRole).value<QColor>();
                if (!c.isValid() ||
                    cell.data(Qt::AccessibleTextRole).toString() != colorCellAccessibleText(c))
                    return false;
            }
            return true;
        };

        auto categorized = std::make_unique<OpenSWMM::Render::CategorizedRenderer>();
        categorized->setClassifyAttribute("maxDepth");
        // No symbol colors: the panel gives each row its own swatch color.
        categorized->addCategory({QStringLiteral("1"), {}, {}});
        categorized->addCategory({QStringLiteral("2"), {}, {}});
        layer.setKindRenderer(SWMMModelLayer::CatJunctions, std::move(categorized));
        const auto *catEntry = RendererPanelRegistry::instance().find("categorized");
        QVERIFY(catEntry);
        std::unique_ptr<IRendererPanel> catPanel(catEntry->factory(
            RendererPanelContext::resolve(&layer, SWMMModelLayer::CatJunctions), nullptr));
        QVERIFY(catPanel);
        QVERIFY(colourColumnReadable(catPanel.get()));
        QVERIFY(pickRedInFirstRow(catPanel.get()));

        auto rules = std::make_unique<OpenSWMM::Render::RuleBasedRenderer>();
        rules->addRule({QStringLiteral("maxDepth > 1"), QStringLiteral("deep"), {}});
        rules->addRule({QString(), QStringLiteral("other"), {}});
        layer.setKindRenderer(SWMMModelLayer::CatJunctions, std::move(rules));
        const auto *ruleEntry = RendererPanelRegistry::instance().find("rule");
        QVERIFY(ruleEntry);
        std::unique_ptr<IRendererPanel> rulePanel(ruleEntry->factory(
            RendererPanelContext::resolve(&layer, SWMMModelLayer::CatJunctions), nullptr));
        QVERIFY(rulePanel);
        QVERIFY(colourColumnReadable(rulePanel.get()));
        QVERIFY(pickRedInFirstRow(rulePanel.get()));
    }
    /** @brief Verify graduated and categorized panels expose base-symbol controls and graduated size-by-value toggles their enabled state. */
    void classifiedRenderersKeepBaseSymbolControls()
    { // C2
        SWMMModelLayer layer(fixture());
        QList<QString> warnings, errors;
        QVERIFY(layer.loadModel(warnings, errors));
        auto graduated = std::make_unique<OpenSWMM::Render::GraduatedRenderer>();
        graduated->setClassifyAttribute("maxDepth");
        layer.setKindRenderer(SWMMModelLayer::CatJunctions, std::move(graduated));
        const auto *entry = RendererPanelRegistry::instance().find("graduated");
        QVERIFY(entry);
        std::unique_ptr<IRendererPanel> panel(entry->factory(
            RendererPanelContext::resolve(&layer, SWMMModelLayer::CatJunctions), nullptr));
        QVERIFY(panel);
        auto *group = panel->findChild<QWidget *>("baseSymbolGroup");
        QVERIFY(group);
        auto *size = group->findChild<QDoubleSpinBox *>("baseSymbolSize");
        QVERIFY(size);
        QCOMPARE(layer.junctionSymbol().size, 8.);
        size->setValue(12);
        QCOMPARE(layer.junctionSymbol().size,
                 12.); // painted size follows without leaving Graduated
        QVERIFY(size->isEnabled());
        QCheckBox *axis = nullptr;
        for (auto *box : panel->findChildren<QCheckBox *>())
            if (box->text() == "Size by value") {
                axis = box;
                break;
            }
        QVERIFY(axis);
        axis->setChecked(true);
        QVERIFY(!size->isEnabled());
        axis->setChecked(false);
        QVERIFY(size->isEnabled());
        const auto *categorized = RendererPanelRegistry::instance().find("categorized");
        QVERIFY(categorized);
        layer.setKindRenderer(SWMMModelLayer::CatJunctions,
                              std::make_unique<OpenSWMM::Render::CategorizedRenderer>());
        std::unique_ptr<IRendererPanel> catPanel(categorized->factory(
            RendererPanelContext::resolve(&layer, SWMMModelLayer::CatJunctions), nullptr));
        QVERIFY(catPanel);
        QVERIFY(catPanel->findChild<QWidget *>("baseSymbolGroup"));
    }
    /** @brief Verify constructing a graduated results panel assigns the displayed nonempty field to both renderer state and JSON. */
    void graduatedPanelStoresTheShownAttribute()
    { // C3
        const QString out = artifactPath("run.out");
        SWMMModelLayer model(fixture());
        QList<QString> warnings, errors;
        QVERIFY(model.loadModel(warnings, errors));
        SWMMResultsLayer results(out, &model);
        QVERIFY(results.openResults(warnings, errors));
        results.setKindRenderer(SWMMModelLayer::CatConduits,
                                std::make_unique<OpenSWMM::Render::GraduatedRenderer>());
        /** @brief Borrow the current results conduit renderer as a graduated renderer.
         * Returns: the layer-owned renderer, or nullptr when the active renderer has another type; callers must not delete it. */
        auto current = [&] {
            return dynamic_cast<OpenSWMM::Render::GraduatedRenderer *>(
                results.kindRenderer(SWMMModelLayer::CatConduits));
        };
        QVERIFY(current());
        QVERIFY(current()->classifyAttribute().isEmpty());
        const auto *entry = RendererPanelRegistry::instance().find("graduated");
        QVERIFY(entry);
        std::unique_ptr<IRendererPanel> panel(entry->factory(
            RendererPanelContext::resolve(&results, SWMMModelLayer::CatConduits), nullptr));
        QVERIFY(panel);
        QComboBox *picker = nullptr;
        for (auto *combo : panel->findChildren<QComboBox *>())
            if (combo->findData("flow") >= 0 && combo->findData(QString()) < 0) {
                picker = combo;
                break;
            }
        QVERIFY(picker);
        QVERIFY(current());
        QVERIFY(!current()->classifyAttribute().isEmpty());
        QCOMPARE(current()->classifyAttribute(), picker->currentData().toString());
        QCOMPARE(current()->toJson().value("classifyAttribute").toString(),
                 picker->currentData().toString());
    }
    /** @brief Verify decimal formatting, JSON persistence, editor updates and rendered field/expression labels agree.
     * Uses the shared run output and requires three-decimal head text and one-decimal expression text. */
    void labelDecimalsFormatNumbers()
    { // C4
        using OpenSWMM::Render::LabelConfig;
        QCOMPARE(LabelConfig::formatValue(0.004123456789012345, -1), QString("0.00412346"));
        QCOMPARE(LabelConfig::formatValue(0.004123456789012345, 3), QString("0.004"));
        QCOMPARE(LabelConfig::formatValue(QString("J1"), 3), QString("J1"));
        QCOMPARE(LabelConfig::formatValue(7, 2), QString("7"));
        LabelConfig cfg;
        cfg.decimals = 3;
        LabelConfig back;
        back.fromJson(cfg.toJson());
        QCOMPARE(back.decimals, 3);
        back.fromJson(LabelConfig().toJson());
        QCOMPARE(back.decimals, -1);
        LabelConfigEditor editor;
        auto *spin = editor.findChild<QSpinBox *>("labelDecimals");
        QVERIFY(spin);
        QCOMPARE(spin->value(), -1);
        spin->setValue(2);
        QCOMPARE(editor.config().decimals, 2);
        const QString out = artifactPath("run.out");
        SWMMModelLayer model(fixture());
        QList<QString> warnings, errors;
        QVERIFY(model.loadModel(warnings, errors));
        SWMMResultsLayer results(out, &model);
        QVERIFY(results.openResults(warnings, errors));
        QGraphicsScene scene;
        auto config = results.labelConfig();
        config.enabled = true;
        config.fieldName = "head";
        config.decimals = 3;
        results.setLabelConfig(config);
        results.populateScene(&scene, MapExtent(0, 0, 100, 100), model.srs());
        /** @brief Collect visible simple-text labels from the captured scene.
         * Returns: an independent QStringList of visible QGraphicsSimpleTextItem text in scene iteration order; does not own or change scene items. */
        const auto texts = [&] {
            QStringList labels;
            for (auto *item : scene.items())
                if (auto *label = dynamic_cast<QGraphicsSimpleTextItem *>(item))
                    if (label->isVisible())
                        labels.append(label->text());
            return labels;
        };
        QVERIFY2(texts().contains("100.000"), qPrintable(texts().join(", ")));
        config.expression = "{name}: {head}";
        config.decimals = 1;
        results.setLabelConfig(config);
        results.refreshScene(&scene, MapExtent(0, 0, 100, 100), model.srs());
        QVERIFY2(texts().contains("J1: 100.0"), qPrintable(texts().join(", ")));
        results.depopulateScene(&scene);
    }
    /** @brief Verify context-menu Move Up/Down moves the conduits header past visible categories despite hidden categories in the underlying order. */
    void objectBrowserMoveUpStepsPastHiddenCategories()
    { // C5
        SWMMModelLayer layer(fixture());
        QList<QString> warnings, errors;
        QVERIFY(layer.loadModel(warnings, errors));
        SelectionManager selection;
        ObjectBrowserPanel panel;
        panel.setProject(&layer, &selection, nullptr);
        panel.resize(360, 480);
        panel.show();
        auto *view = panel.findChild<QTreeView *>();
        QVERIFY(view);
        auto *model = view->model();
        QVERIFY(model);
        QApplication::processEvents();
        QModelIndex conduits = categoryRow(model, SWMMModelLayer::CatConduits);
        QVERIFY(conduits.isValid());
        QCOMPARE(conduits.row(),
                 2); // Junctions, Outfalls, Conduits visible; Storage/Dividers hidden
        pickMenuAction("Move Up");
        QMetaObject::invokeMethod(&panel, "onContextMenuRequested", Qt::DirectConnection,
                                  Q_ARG(QPoint, view->visualRect(conduits).center()));
        QTRY_COMPARE(categoryRow(model, SWMMModelLayer::CatConduits).row(), 1);
        const auto order = layer.categoryOrder();
        QVERIFY(order.indexOf(SWMMModelLayer::CatConduits) <
                order.indexOf(SWMMModelLayer::CatOutfalls));
        conduits = categoryRow(model, SWMMModelLayer::CatConduits);
        pickMenuAction("Move Down");
        QMetaObject::invokeMethod(&panel, "onContextMenuRequested", Qt::DirectConnection,
                                  Q_ARG(QPoint, view->visualRect(conduits).center()));
        QTRY_COMPARE(categoryRow(model, SWMMModelLayer::CatConduits).row(), 2);
    }
    /** @brief Verify numeric metadata and real table/property editors use field-specific increments and precision.
     * Checks length step 1 and roughness step 0.001, setter mappings and unknown-property absence. */
    void numericEditorsStepByField()
    { // C7
        using openswmmvis::columnSpecForProperty;
        using openswmmvis::columnStep;
        const auto length = columnSpecForProperty("length");
        QVERIFY(length);
        QCOMPARE(columnStep(*length), 1.0);
        QCOMPARE(length->decimals, 2);
        const auto roughness = columnSpecForProperty("roughness");
        QVERIFY(roughness);
        QCOMPARE(columnStep(*roughness), 0.001);
        QCOMPARE(roughness->decimals, 4);
        const auto nImperv = columnSpecForProperty("nImperv");
        QVERIFY(nImperv);
        QCOMPARE(columnStep(*nImperv), 0.001);
        const auto area = columnSpecForProperty("area");
        QVERIFY(area);
        QCOMPARE(area->setter, QString("subcatch_area"));
        const auto startup = columnSpecForProperty("startupDepth");
        QVERIFY(startup);
        QCOMPARE(startup->setter, QString("link_pump_startup_depth"));
        QVERIFY(!columnSpecForProperty("noSuchProperty"));
        QWidget host;
        openswmmvis::NumericDelegate tableDelegate(nullptr, 0, 1e9, 2, 1.0);
        std::unique_ptr<QWidget> tableEditor(
            tableDelegate.createEditor(&host, QStyleOptionViewItem(), QModelIndex()));
        auto *tableSpin = qobject_cast<QDoubleSpinBox *>(tableEditor.get());
        QVERIFY(tableSpin);
        QCOMPARE(tableSpin->singleStep(), 1.0);
        SWMMModelLayer layer(fixture());
        QList<QString> warnings, errors;
        QVERIFY(layer.loadModel(warnings, errors));
        PropertiesPanel panel;
        auto *tree = panel.findChild<QTreeView *>();
        QVERIFY(tree);
        auto *delegate = tree->itemDelegate();
        QVERIFY(delegate);
        SWMMConduitPropertyAdapter adapter(layer.engine(), "C_MAIN");
        QPropertyModel properties(nullptr);
        properties.setData(QVariant::fromValue<QObject *>(&adapter));
        /** @brief Find a property-model row by the adapter's display label.
         * Argument `property`: adapter property name converted to its display label before recursive matching.
         * Returns: first matching column-zero index, or invalid when absent; borrows the captured adapter and model. */
        auto rowFor = [&](const QString &property) {
            const QString label = adapter.displayLabelFor(property);
            return findRow(&properties, [&](const QModelIndex &idx) {
                return idx.data(Qt::DisplayRole).toString() == label;
            });
        };
        const QModelIndex lengthRow = rowFor("length");
        QVERIFY(lengthRow.isValid());
        std::unique_ptr<QWidget> lengthEditor(delegate->createEditor(
            &host, QStyleOptionViewItem(), lengthRow.sibling(lengthRow.row(), 1)));
        auto *lengthSpin = lengthEditor->findChild<QDoubleSpinBox *>();
        QVERIFY(lengthSpin);
        QCOMPARE(lengthSpin->singleStep(), 1.0);
        QCOMPARE(lengthSpin->decimals(), 2);
        const QModelIndex roughRow = rowFor("roughness");
        QVERIFY(roughRow.isValid());
        std::unique_ptr<QWidget> roughEditor(delegate->createEditor(
            &host, QStyleOptionViewItem(), roughRow.sibling(roughRow.row(), 1)));
        auto *roughSpin = roughEditor->findChild<QDoubleSpinBox *>();
        QVERIFY(roughSpin);
        QCOMPARE(roughSpin->singleStep(), 0.001);
        QCOMPARE(roughSpin->decimals(), 4);
        adapter.setRoughness(.123456789);
        const auto roughValue = roughRow.sibling(roughRow.row(), 1);
        delegate->setEditorData(roughEditor.get(), roughValue);
        delegate->setModelData(roughEditor.get(), &properties, roughValue);
        QCOMPARE(adapter.roughness(), .123456789);
        roughSpin->selectAll();
        QTest::keyClicks(roughSpin, "0.025");
        delegate->setModelData(roughEditor.get(), &properties, roughValue);
        QCOMPARE(adapter.roughness(), .025);
    }
    /** @brief Verify the pollutant context menu offers Edit without Properties and opens a visible editor for TRACER. */
    void objectBrowserEditOpensPollutantEditor()
    { // C8 (+ C6: no Properties… row)
        SWMMModelLayer layer(tutorialModelPath("transport_demo.inp"));
        QList<QString> warnings, errors;
        QVERIFY(layer.loadModel(warnings, errors));
        SelectionManager selection;
        ObjectBrowserPanel panel;
        panel.setProject(&layer, &selection, nullptr);
        panel.resize(360, 600);
        panel.show();
        auto *view = panel.findChild<QTreeView *>();
        QVERIFY(view);
        auto *model = view->model();
        QVERIFY(model);
        QApplication::processEvents();
        const QModelIndex pollutants = findRow(model, [](const QModelIndex &idx) {
            return !idx.data(SWMMObjectTreeModel::RoleIsLeaf).toBool() &&
                   idx.data(SWMMObjectTreeModel::RoleSection).toInt() ==
                       SWMMObjectTreeModel::SectionData &&
                   idx.data(SWMMObjectTreeModel::RoleDataCategory).toInt() ==
                       int(SWMMModelLayer::DataPollutants);
        });
        QVERIFY(pollutants.isValid());
        view->expand(pollutants);
        QApplication::processEvents();
        const QModelIndex tracer = model->index(0, 0, pollutants);
        QVERIFY(tracer.isValid());
        QCOMPARE(tracer.data(Qt::DisplayRole).toString(), QString("TRACER"));
        view->scrollTo(tracer);
        QApplication::processEvents();
        QStringList offered;
        pickMenuAction("Edit…", &offered);
        QMetaObject::invokeMethod(&panel, "onContextMenuRequested", Qt::DirectConnection,
                                  Q_ARG(QPoint, view->visualRect(tracer).center()));
        QTRY_VERIFY(panel.findChild<PollutantEditorDialog *>() != nullptr);
        auto *dialog = panel.findChild<PollutantEditorDialog *>();
        QTRY_VERIFY(dialog->isVisible());
        QCOMPARE(dialog->nameEdit()->text(), QString("TRACER"));
        QVERIFY(offered.contains("Edit…"));
        QVERIFY(!offered.contains("Properties…"));
        dialog->close();
    }
    /** @brief Verify invalid pollutant/node identifiers are refused and valid renames survive model serialization.
     * Dismisses the invalid-name modal, reopens the renamed pollutant and checks its initial-quality table header. */
    void dataObjectNamesMustBeSwmmIdentifiers()
    { // C10
        QVERIFY(!openswmmvis::swmmIdentifierProblem("Total Nitrogen").isEmpty());
        QVERIFY(!openswmmvis::swmmIdentifierProblem("a;b").isEmpty());
        QVERIFY(!openswmmvis::swmmIdentifierProblem("[x]").isEmpty());
        QVERIFY(openswmmvis::swmmIdentifierProblem("Total_Nitrogen").isEmpty());
        QVERIFY(openswmmvis::swmmIdentifierProblem("TotalN").isEmpty());
        SWMMModelLayer layer(tutorialModelPath("transport_demo.inp"));
        QList<QString> warnings, errors;
        QVERIFY(layer.loadModel(warnings, errors));
        auto *registry = qobject_cast<openswmmvis::pollutant::PollutantRegistry *>(
            layer.ensurePollutantRegistry());
        QVERIFY(registry);
        PollutantEditorDialog dialog(registry, &layer);
        dialog.openForPollutant("TRACER");
        QCOMPARE(dialog.nameEdit()->text(), QString("TRACER"));
        dialog.nameEdit()->setText("Total Nitrogen");
        closeNextMessageBox();
        emit dialog.nameEdit()->editingFinished();
        QVERIFY(!registry->hasName("Total Nitrogen"));
        QVERIFY(registry->hasName("TRACER"));
        QCOMPARE(dialog.nameEdit()->text(), QString("TRACER"));
        dialog.nameEdit()->setText("Total_Nitrogen");
        emit dialog.nameEdit()->editingFinished();
        QVERIFY(registry->hasName("Total_Nitrogen"));
        const QString saved = artifactPath("batch3/transport_renamed.inp");
        QVERIFY(QDir().mkpath(QFileInfo(saved).absolutePath()));
        QCOMPARE(swmm_model_write(layer.engine(), saved.toUtf8().constData()), SWMM_OK);
        SWMMModelLayer reopened(saved);
        QVERIFY(reopened.loadModel(warnings, errors));
        QVERIFY(swmm_pollutant_index(reopened.engine(), "Total_Nitrogen") >= 0);
        SWMMAttributeTableModel table;
        table.setSource(&reopened, SWMMModelLayer::CatJunctions);
        QStringList headers;
        for (int c = 0; c < table.columnCount(); ++c)
            headers << table.headerData(c, Qt::Horizontal).toString();
        QVERIFY2(headers.contains("Init. Total_Nitrogen"), qPrintable(headers.join(" | ")));
        dialog.close();
        SWMMModelLayer network(fixture());
        QVERIFY(network.loadModel(warnings, errors));
        QVERIFY(!network.applyRename("J1", "J 1", SWMMModelLayer::kKindNode));
        QVERIFY(network.applyRename("J1", "J_1", SWMMModelLayer::kKindNode));
    }
    /** @brief Verify typing a query leaves map selection intact and explicit Add/Subtract combines the matching conduit references. */
    void attributeTableAddAndSubtractCombineWithMapSelection()
    { // C11
        SWMMModelLayer model(examplePath("site_drainage/site_drainage_model.inp"));
        QList<QString> warnings, errors;
        QVERIFY(model.loadModel(warnings, errors));
        SelectionManager selection;
        AttributeTablePanel panel;
        panel.setProject(&model, &selection, nullptr);
        panel.showModelCategory(&model, int(SWMMModelLayer::CatConduits));
        const QSet<SWMMObjectRef> prior = {SWMMObjectRef(SWMMObjectRef::Link, "C1"),
                                           SWMMObjectRef(SWMMObjectRef::Link, "C2")};
        selection.select(prior, SelectionManager::Replace);
        auto *query = panel.findChild<QLineEdit *>("attributeQuery");
        QVERIFY(query);
        query->setText("Length BETWEEN 10 AND 100");
        QCOMPARE(selection.selection(),
                 prior); // typing the filter alone leaves the map selection alone
        QRadioButton *add = nullptr, *subtract = nullptr;
        for (auto *radio : panel.findChildren<QRadioButton *>()) {
            if (radio->text() == "Add")
                add = radio;
            else if (radio->text() == "Subtract")
                subtract = radio;
        }
        QVERIFY(add);
        QVERIFY(subtract);
        const QSet<SWMMObjectRef> matched = {SWMMObjectRef(SWMMObjectRef::Link, "C7"),
                                             SWMMObjectRef(SWMMObjectRef::Link, "C11")};
        add->setChecked(true);
        QVERIFY(QMetaObject::invokeMethod(&panel, "onQueryApplyClicked", Qt::DirectConnection));
        QCOMPARE(selection.selection(), prior | matched);
        subtract->setChecked(true);
        QVERIFY(QMetaObject::invokeMethod(&panel, "onQueryApplyClicked", Qt::DirectConnection));
        QCOMPARE(selection.selection(), prior);
    }
    /** @brief Verify real gage and subcatchment map tools use preference prefixes RGX/SCX.
     * Simulates clicks and polygon completion and restores both original naming prefixes on scope exit. */
    void addToolsHonourNamingPrefixes()
    { // C12
        auto *prefs = PreferencesManager::instance();
        const QString gagePrefix = prefs->elementNamePrefix("raingage"),
                      subPrefix = prefs->elementNamePrefix("subcatchment");
        const auto restore = qScopeGuard([&] {
            prefs->setElementNamePrefix("raingage", gagePrefix);
            prefs->setElementNamePrefix("subcatchment", subPrefix);
        });
        prefs->setElementNamePrefix("raingage", "RGX");
        prefs->setElementNamePrefix("subcatchment", "SCX");
        MapCanvas canvas;
        canvas.resize(800, 600);
        auto *layer = new SWMMModelLayer(fixture());
        QList<QString> warnings, errors;
        QVERIFY(layer->loadModel(warnings, errors));
        canvas.addLayer(layer, false);
        OpenSWMMVisMapToolAddGage gage(&canvas);
        QMouseEvent press(QEvent::MouseButtonPress, QPointF(120, 120), QPointF(120, 120),
                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        gage.mousePressEvent(&press);
        QVERIFY(swmm_gage_index(layer->engine(), "RGX1") >= 0);
        OpenSWMMVisMapToolAddSubcatchment subcatch(&canvas);
        for (const QPointF &p : {QPointF(200, 200), QPointF(300, 200), QPointF(250, 300)}) {
            QMouseEvent click(QEvent::MouseButtonPress, p, p, Qt::LeftButton, Qt::LeftButton,
                              Qt::NoModifier);
            subcatch.mousePressEvent(&click);
        }
        QKeyEvent finish(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        subcatch.keyPressEvent(&finish);
        QVERIFY(swmm_subcatch_index(layer->engine(), "SCX1") >= 0);
    }
    /** @brief Verify subcatchment scene-graph outline width scales by four and becomes zero when disabled.
     * Measures generated geometry rather than executing a GPU frame. */
    void qsgSubcatchmentOutlineHonoursWidth()
    { // C13
        MapCanvas canvas;
        canvas.resize(800, 600);
        auto *layer = new SWMMModelLayer(examplePath("site_drainage/site_drainage_model.inp"));
        QList<QString> warnings, errors;
        QVERIFY(layer->loadModel(warnings, errors));
        canvas.addLayer(layer, false);
        layer->setGlRenderingEnabled(true);
        /** @brief Set a subcatchment outline width and inspect newly generated scene-graph stroke geometry.
         * Argument `width`: requested outline width in pixels, stored on the captured layer symbol.
         * Returns: transformed transverse stroke length in viewport pixels, or zero for absent/short geometry. Builds and destroys its own scene root and does not perform GPU readback. */
        auto outlineWidthPx = [&](double width) {
            auto symbol = layer->subcatchmentSymbol();
            symbol.outlineWidth = width;
            layer->setSubcatchmentSymbol(symbol);
            FeedbackRenderer renderer;
            renderer.setWidth(800);
            renderer.setHeight(600);
            renderer.setLayer(layer);
            renderer.setMapExtent(canvas.extent());
            std::unique_ptr<QSGNode> root(renderer.updatePaintNode(nullptr, nullptr));
            auto *edge = meshEdgePass(root.get(), 2); // catchFill, catchSelFill, catchEdge
            if (!edge || edge->geometry()->vertexCount() < 6)
                return 0.;
            return meshStrokeWidth(static_cast<QSGTransformNode *>(root.get()), edge);
        };
        const double one = outlineWidthPx(1), four = outlineWidthPx(4);
        QVERIFY(one > 0);
        QVERIFY2(qAbs(four / one - 4) < .05,
                 qPrintable(QString("1 px → %1, 4 px → %2").arg(one).arg(four)));
        QCOMPARE(outlineWidthPx(0), 0.);
    }
    /** @brief Verify global preferences seed new/inherited gage and subcatchment symbols while preserving customized outlines.
     * Checks the node-rendering preference bridge and resets both style families to defaults on scope exit. */
    void preferencesSeedGageAndSubcatchmentSymbols()
    { // C14
        auto *prefs = PreferencesManager::instance();
        const auto restore = qScopeGuard([&] {
            prefs->resetNodeStyleToDefault("subcatchment");
            prefs->resetNodeStyleToDefault("raingage");
        });
        SWMMModelLayer customized("");
        auto symbol = customized.subcatchmentSymbol();
        symbol.outlineWidth = 7;
        customized.setSubcatchmentSymbol(symbol);
        QPen pen = prefs->nodePen("subcatchment");
        pen.setWidthF(3);
        prefs->setNodePen("subcatchment", pen);
        SWMMModelLayer fresh("");
        QCOMPARE(fresh.subcatchmentSymbol().outlineWidth, 3.);
        QCOMPARE(customized.subcatchmentSymbol().outlineWidth, 7.);
        SWMMModelLayer inherited("");
        prefs->setNodeSize("raingage", 14);
        QCOMPARE(inherited.rainGageSymbol().size, 14.);
        NodeRenderingPrefs bridge;
        QCOMPARE(bridge.subcatchmentPen().widthF(), 3.);
        QCOMPARE(bridge.rainGageSize(), 14.);
    }
    /** @brief Verify removing the only conduit interior vertex through an edit command is reversible by undo.
     * Stages a retained one-bend fixture and checks cached vertex counts after redo and undo. */
    void singleBendVertexCanBeDeleted()
    { // C15
        const QString bend = artifactPath("batch3/bend.inp");
        QVERIFY(QDir().mkpath(QFileInfo(bend).absolutePath()));
        QFile base(fixture());
        QVERIFY(base.open(QIODevice::ReadOnly));
        QFile out(bend);
        QVERIFY(out.open(QIODevice::WriteOnly));
        QVERIFY(out.write(base.readAll() + "\n[VERTICES]\nC_MAIN 50 30\n") > 0);
        out.close();
        SWMMModelLayer layer(bend);
        QList<QString> warnings, errors;
        QVERIFY(layer.loadModel(warnings, errors));
        const int idx = layer.linkIndex("C_MAIN");
        QVERIFY(idx >= 0);
        const QVector<QPointF> interior = layer.cachedLinkInteriorVertices(idx);
        QCOMPARE(interior.size(), 1);
        const QVector<QPointF> none = EditGeometry::removedAt(interior, 0);
        QVERIFY(none.isEmpty());
        EditVertexCommand command(&layer, idx, interior, none, 0, 0, false, nullptr);
        command.redo();
        QCOMPARE(layer.cachedLinkInteriorVertices(idx).size(), 0);
        command.undo();
        QCOMPARE(layer.cachedLinkInteriorVertices(idx).size(), 1);
    }
};

/** @brief Run feedback widget tests with retained, isolated INI settings.
 * @param[in] argc Process argument count passed to QApplication and QtTest.
 * @param[in,out] argv Process argument array, mutable by QApplication; must satisfy its standard lifetime contract.
 * @return QtTest execution result. Creates the artifact settings directory, sets the user-scope INI path and runs the test object. */
int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    const QString settingsDir = artifactPath("settings");
    QDir().mkpath(settingsDir);
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir);
    TestUserFeedback test;
    return QTest::qExec(&test, argc, argv);
}
#include "test_user_feedback.moc"
