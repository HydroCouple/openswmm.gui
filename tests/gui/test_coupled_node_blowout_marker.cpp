/**
 * @file test_coupled_node_blowout_marker.cpp
 * @brief Sealed-lid blowout marker: the Coupled Nodes style and legend, the mesh layer's
 *        markers, the 2D results sources (sidecar and live), the runner's per-tick states and
 *        the project window's frame-follow.
 *
 * The engine runs the manual's coupling structures deck (J_MH has a sealed lid, which blows
 * out seconds into the pulse) with a 30 min BLOWOUT_DURATION on J_MH, so the sidecar holds
 * blown-out frames and then sealed ones (the lid is capped when the 30 min run out and its pond
 * moves onto the plaza). The run's model copy, report, 2D sidecar and the J_MH lid transitions
 * it polled stay under tests/gui/data/output_blowout_marker/ for review, with the rendered
 * marker images.
 */

#include "io/hdf5lock.h"
#include "io/mesh2dh5reader.h"
#include "layers/swmm2dmeshlayer.h"
#include "layers/swmm2dresultslayer.h"
#include "map/mapcanvas.h"
#include "map/swmm2dmeshqsgrenderer.h"
#include "map/swmm2dresultsqsgrenderer.h"
#include "map/swmmlayerqsgrenderer.h"
#include "core/preferencesmanager.h"
#include "mesh/meshresult.h"
#include "render/sublayers/couplednodesublayer.h"
#include "simulation/simulationrunner.h"
#include "swmmvis.h"
#include "swmmvisprojectwindow.h"
#include "ui/dialogs/swmm2dmeshstylepanel.h"
#include "ui/widgets/colorbutton.h"
#include "layers/swmmmodellayer.h"
#include <openswmm/engine/openswmm_2d.h>
#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_nodes.h>
#include <QApplication>
#include <QDir>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFile>
#include <QGraphicsScene>
#include <QImage>
#include <QMdiArea>
#include <QPainter>
#include <QQmlEngine>
#include <QSGGeometryNode>
#include <QSGNode>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardItemModel>
#include <QStandardPaths>
#include <QTextStream>
#include <QThreadPool>
#include <QTreeView>
#include <QTimeZone>
#include <QtTest>
#include <atomic>
#include <chrono>
#include <memory>
#include <thread>
#include <vector>

using OpenSWMM::Render::CoupledNodeStyle;
using OpenSWMM::Render::CoupledNodeSublayer;

namespace
{
const QString kRoot = QStringLiteral(SWMMVIS_BLOWOUT_OUTPUT_DIR);
const QString kNode = QStringLiteral("J_MH");

/** @return Six vertices, four cells; vertex 4 maps J_MH and cell 2 couples J_CELL. */
mesh::MeshResult geometry()
{
    mesh::MeshResult m;
    for (auto p : {QPointF(0, 0), QPointF(10, 0), QPointF(20, 0), QPointF(20, 10), QPointF(10, 10),
                   QPointF(0, 10)})
        m.vertices.append({p, 100});
    m.triangles = {{0, 1, 4}, {0, 4, 5}, {1, 2, 3}, {1, 3, 4}};
    m.vertices[4].coupledNode = kNode;
    mesh::CellCoupling cell;
    cell.tri = 2;
    cell.nodeId = QStringLiteral("J_CELL");
    m.cellCouplings.append(cell);
    return m;
}

/** @return The CPU scene of @p mesh over scene x -5..25, y -15..5 (10 px per meter). */
QImage render(SWMM2DMeshLayer &mesh, const QString &file)
{
    QGraphicsScene scene;
    mesh.populateScene(&scene, MapExtent(0, 0, 20, 10), nullptr);
    QImage image(300, 200, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::white);
    QPainter painter(&image);
    scene.render(&painter, QRectF(0, 0, 300, 200), QRectF(-5, -15, 30, 20));
    painter.end();
    image.save(file);
    mesh.depopulateScene(&scene);
    return image;
}

/** @return Image pixel of scene point @p pt in render(). */
QPoint pixelOf(QPointF pt)
{
    return QPoint(qRound((pt.x() + 5.0) * 10.0), qRound((pt.y() + 15.0) * 10.0));
}

/** @return True when @p c is clearly the default blown-out red (not the coupled orange). */
bool blownRed(QRgb c)
{
    return qRed(c) > 150 && qGreen(c) < 110 && qBlue(c) < 110;
}

/** @brief Exposes the scene-graph build without a window. */
class MeshRenderer : public SWMM2DMeshQSGRenderer
{
public:
    QSGNode *sync(QSGNode *old = nullptr) { return updatePaintNode(old, nullptr); }
};

/** @return Per-vertex-colored scene-graph vertices in the blown-out red. */
int redVertices(QSGNode *root)
{
    int count = 0;
    QVector<QSGNode *> pending{root};
    for (qsizetype n = 0; n < pending.size(); ++n) {
        for (auto *c = pending[n]->firstChild(); c; c = c->nextSibling())
            pending.append(c);
        if (pending[n]->type() != QSGNode::GeometryNodeType)
            continue;
        const auto *g = static_cast<QSGGeometryNode *>(pending[n])->geometry();
        if (!g || g->attributeCount() != 2)
            continue;
        const auto *v = g->vertexDataAsColoredPoint2D();
        for (int i = 0; i < g->vertexCount(); ++i)
            if (blownRed(qRgb(v[i].r, v[i].g, v[i].b)))
                ++count;
    }
    return count;
}
} // namespace

class TestCoupledNodeBlowoutMarker : public QObject
{
    Q_OBJECT

    QString m_h5;          ///< 2D sidecar of the engine run
    bool m_sealed = false; ///< the run polled J_MH sealed
    bool m_blown = false;  ///< the run polled J_MH blown out
    bool m_others = false; ///< the run polled a lid state on a node without a surcharge depth
    bool m_capped = false; ///< the run polled J_MH sealed again after its blowout

    /** @return Copy of the coupling structures deck in a fresh @p sub folder; with @p recap
     *  J_MH re-caps 30 min after its blowout instead of the 24 h default. */
    QString deckIn(const QString &sub, bool recap = false)
    {
        const QString dir = kRoot + "/" + sub;
        QDir(dir).removeRecursively();
        if (!QDir().mkpath(dir))
            return {};
        const QString inp = dir + "/coupling_structures.inp";
        if (!QFile::copy(QStringLiteral(SWMMVIS_COUPLING_DECK), inp))
            return {};
        if (!recap)
            return inp;
        QFile f(inp);
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
            return {};
        QString text = QString::fromUtf8(f.readAll());
        f.close();
        const QString row = QStringLiteral("J_MH   MANHOLE D=1.2 LID_OPEN_FRACTION=0.5");
        if (text.count(row) != 1)
            return {};
        text.replace(row, row + QStringLiteral(" BLOWOUT_DURATION=00:30:00"));
        f.setPermissions(f.permissions() | QFileDevice::WriteOwner);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
            return {};
        f.write(text.toUtf8());
        return inp;
    }

    /** @return Frame indices of the sidecar whose J_MH lid is blown out. */
    QList<int> blownFrames()
    {
        HDF5Mesh2DSource source;
        QList<int> frames;
        QStringList blown;
        if (source.open(m_h5))
            for (int t = 0; t < source.timeCount(); ++t)
                if (source.readBlownOutLidsAt(t, blown) && blown.contains(kNode))
                    frames.append(t);
        return frames;
    }

private slots:
    /** @brief Isolate settings, then run the deck through the C API polling the lid states. */
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        qputenv("QT_QUICK_BACKEND", "software");
        qputenv("OPENSWMM_2D_BACKEND", "cpu");
        qunsetenv("SWMMVIS_OPEN_ON_STARTUP");
        QCoreApplication::setOrganizationName("OpenSWMMBlowoutMarkerTest");
        QCoreApplication::setApplicationName("BlowoutMarker");
        QVERIFY(QDir().mkpath(kRoot));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, kRoot + "/qt-settings");
        QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, kRoot + "/qt-settings");
        qmlRegisterType<SWMMLayerQSGRenderer>("OpenSWMM", 1, 0, "SWMMLayerQSGRenderer");
        qmlRegisterType<SWMM2DMeshQSGRenderer>("OpenSWMM", 1, 0, "SWMM2DMeshQSGRenderer");
        qmlRegisterType<SWMM2DResultsQSGRenderer>("OpenSWMM", 1, 0, "SWMM2DResultsQSGRenderer");

        const QString inp = deckIn(QStringLiteral("run"), true);
        QVERIFY(!inp.isEmpty());
        const QString dir = QFileInfo(inp).absolutePath();
        SWMM_Engine e = swmm_engine_create();
        QCOMPARE(swmm_engine_open(e, inp.toUtf8().constData(),
                                  (dir + "/coupling_structures.rpt").toUtf8().constData(),
                                  (dir + "/coupling_structures.out").toUtf8().constData(), nullptr),
                 SWMM_OK);
        QCOMPARE(swmm_engine_initialize(e), SWMM_OK);
        QCOMPARE(swmm_engine_start(e, 1), SWMM_OK);
        const int n = swmm_node_count(e);
        const int jmh = swmm_node_index(e, kNode.toUtf8().constData());
        QVERIFY(n > 0 && jmh >= 0);
        QFile log(dir + "/lid_transitions.csv");
        QVERIFY(log.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
        QTextStream csv(&log);
        csv << "elapsed_days,J_MH_state\n";
        std::vector<int> codes(std::size_t(n), 0);
        int last = -1;
        double elapsed = 0;
        int rc = SWMM_OK;
        do {
            rc = swmm_engine_step(e, &elapsed);
            if (rc != SWMM_OK || swmm_node_get_2d_lid_states_bulk(e, codes.data(), n) != SWMM_OK)
                continue;
            for (int i = 0; i < n; ++i)
                if (i != jmh && codes[std::size_t(i)] != 0)
                    m_others = true;
            const int state = codes[std::size_t(jmh)];
            m_capped = m_capped || (m_blown && state == 1);
            m_sealed = m_sealed || state == 1;
            m_blown = m_blown || state == 2;
            if (state != last)
                csv << QString::number(elapsed, 'g', 10) << ',' << state << '\n';
            last = state;
        } while (rc == SWMM_OK && elapsed > 0);
        QCOMPARE(rc, SWMM_OK);
        QCOMPARE(swmm_engine_end(e), SWMM_OK);
        swmm_engine_report(e);
        swmm_engine_close(e);
        swmm_engine_destroy(e);
        log.close();
        QVERIFY2(m_sealed && m_blown && m_capped,
                 "the J_MH lid must hold, blow out and be capped after BLOWOUT_DURATION");
        QVERIFY2(!m_others, "only J_MH has a surcharge depth");
        m_h5 = dir + "/coupling_structures.2d.h5";
        QVERIFY2(QFileInfo::exists(m_h5), qPrintable(m_h5));
    }

    /** @brief Marker defaults, clamps, JSON round trip; the legend row only with sealed lids. */
    void styleRoundTripsAndLegendListsTheMarkerOnlyWithSealedLids()
    {
        CoupledNodeSublayer sub(QStringLiteral("coupled"));
        auto *style = sub.coupledStyle();
        QCOMPARE(style->blownOutColor(), QColor(211, 47, 47, 235));
        QCOMPARE(style->blownOutSizePx(), 20.0);
        QSignalSpy changed(style, &CoupledNodeStyle::styleChanged);
        style->setBlownOutColor(QColor(10, 20, 30, 200));
        style->setBlownOutSizePx(99.0);
        QCOMPARE(style->blownOutSizePx(), 40.0);
        QCOMPARE(changed.count(), 2);
        style->setBlownOutSizePx(40.0);
        QCOMPARE(changed.count(), 2);

        CoupledNodeStyle copy;
        copy.fromJson(style->toJson());
        QCOMPARE(copy.blownOutColor(), QColor(10, 20, 30, 200));
        QCOMPARE(copy.blownOutSizePx(), 40.0);
        CoupledNodeStyle older; // a style saved before the marker keeps the defaults
        older.fromJson(QJsonObject{{QStringLiteral("markerSizePx"), 6.0}});
        QCOMPARE(older.blownOutColor(), QColor(211, 47, 47, 235));
        QCOMPARE(older.blownOutSizePx(), 20.0);

        // Distinct glyph: diamond, or a triangle when the coupled markers are diamonds.
        QCOMPARE(CoupledNodeStyle::blownOutShape(0), 3);
        QCOMPARE(CoupledNodeStyle::blownOutShape(3), 2);

        QCOMPARE(sub.legendSymbolItems().size(), 1);
        QSignalSpy invalidated(&sub, &CoupledNodeSublayer::invalidated);
        sub.setSealedLidsPresent(true);
        sub.setSealedLidsPresent(true);
        QCOMPARE(invalidated.count(), 1);
        const auto rows = sub.legendSymbolItems();
        QCOMPARE(rows.size(), 2);
        QCOMPARE(rows[1].label, QStringLiteral("Blown-out lid"));
        QCOMPARE(rows[1].sublayerId, QStringLiteral("coupled"));
        QCOMPARE(rows[1].symbol.layers.size(), 1);
        QCOMPARE(rows[1].symbol.layers[0].props.value(QStringLiteral("sizePx")).toDouble(), 40.0);
    }

    /** @brief The Coupled Nodes style page edits the blown-out marker's color and size. */
    void stylePageEditsTheBlownOutMarker()
    {
        SWMM2DMeshLayer mesh{geometry(), QStringLiteral("blowout-panel.2dm")};
        openswmmvis::ui::Swmm2DMeshStylePanel panel(&mesh);
        auto *tree = panel.findChild<QTreeView *>(QStringLiteral("meshRowList"));
        auto *model = tree ? qobject_cast<QStandardItemModel *>(tree->model()) : nullptr;
        QVERIFY(model && model->rowCount() > 0);
        const auto hits =
            model->match(model->index(0, 0), Qt::UserRole, mesh.coupledNodeSublayer()->id(), 1,
                         Qt::MatchExactly | Qt::MatchRecursive);
        QCOMPARE(hits.size(), 1);
        tree->setCurrentIndex(hits.first());
        QDoubleSpinBox *size = nullptr;
        QTRY_VERIFY(size = panel.findChild<QDoubleSpinBox *>(QStringLiteral("blownOutSizeSpin")));
        auto *color =
            panel.findChild<openswmmvis::ui::ColorButton *>(QStringLiteral("blownOutColorButton"));
        QVERIFY(color);
        auto *style = mesh.coupledNodeSublayer()->coupledStyle();
        QCOMPARE(color->color(), style->blownOutColor());
        QCOMPARE(size->value(), style->blownOutSizePx());
        size->setValue(12.0);
        QCOMPARE(style->blownOutSizePx(), 12.0);
        color->setColor(QColor(120, 0, 160, 255));
        QCOMPARE(style->blownOutColor(), QColor(120, 0, 160, 255));
    }

    /** @brief Markers sit on the mapped vertex and the coupled cell's centroid and draw red. */
    void meshLayerDrawsBlownOutMarkersOnVerticesAndCells()
    {
        const QString dir = kRoot + "/render";
        QVERIFY(QDir().mkpath(dir));
        SWMM2DMeshLayer mesh{geometry(), QStringLiteral("blowout.2dm")};
        QVERIFY(mesh.coupledNodeSublayer());
        QVERIFY(mesh.blownOutMarkerPoints().isEmpty());
        QVERIFY(!mesh.coupledNodeSublayer()->sealedLidsPresent());

        QSignalSpy repaint(&mesh, &SWMM2DMeshLayer::repaintRequested);
        mesh.setBlownOutNodes({}, true); // sealed lids, none blown: the legend row appears
        QVERIFY(mesh.coupledNodeSublayer()->sealedLidsPresent());
        QVERIFY(mesh.blownOutMarkerPoints().isEmpty());
        const QImage sealed = render(mesh, dir + "/sealed.png");

        int before = repaint.count();
        mesh.setBlownOutNodes({kNode, QStringLiteral("J_CELL"), QStringLiteral("NOT_MAPPED")},
                              true);
        QCOMPARE(repaint.count(), before + 1);
        mesh.setBlownOutNodes({kNode, QStringLiteral("J_CELL"), QStringLiteral("NOT_MAPPED")},
                              true);
        QCOMPARE(repaint.count(), before + 1); // same set: no repaint
        const QVector<QPointF> points = mesh.blownOutMarkerPoints();
        QCOMPARE(points.size(), 2);
        QCOMPARE(points[0], QPointF(10, -10)); // vertex 4 at (10, 10); scene y is flipped
        QVERIFY(qAbs(points[1].x() - 50.0 / 3.0) < 1e-9 && qAbs(points[1].y() + 10.0 / 3.0) < 1e-9);

        const QImage blown = render(mesh, dir + "/blown.png");
        for (const QPointF &pt : points) {
            const QPoint px = pixelOf(pt);
            QVERIFY2(!blownRed(sealed.pixel(px)), qPrintable(QString::number(px.x())));
            QVERIFY2(blownRed(blown.pixel(px)), qPrintable(QString::number(px.x())));
        }

        mesh.coupledNodeSublayer()->setVisible(false); // the marker belongs to the pass
        QVERIFY(!blownRed(render(mesh, dir + "/pass_hidden.png").pixel(pixelOf(points[0]))));
        mesh.coupledNodeSublayer()->setVisible(true);

        before = repaint.count();
        mesh.setBlownOutNodes({}, false);
        QVERIFY(repaint.count() > before);
        QVERIFY(!mesh.coupledNodeSublayer()->sealedLidsPresent());
        QVERIFY(!blownRed(render(mesh, dir + "/recapped.png").pixel(pixelOf(points[0]))));
    }

    /** @brief The scene-graph pass draws the markers at any zoom and drops them when cleared. */
    void sceneGraphDrawsBlownOutMarkersAtAnyZoom()
    {
        SWMM2DMeshLayer mesh{geometry(), QStringLiteral("blowout-qsg.2dm")};
        mesh.setActiveMesh(true);
        MeshRenderer renderer;
        renderer.setWidth(300);
        renderer.setHeight(200);
        renderer.setMapExtent(MapExtent(-5, -5, 25, 15));
        renderer.setLayer(&mesh);
        std::unique_ptr<QSGNode> root(renderer.sync());
        QCOMPARE(redVertices(root.get()), 0);

        mesh.setBlownOutNodes({kNode, QStringLiteral("J_CELL")}, true);
        root.reset(renderer.sync(root.release()));
        const int near = redVertices(root.get());
        QVERIFY(near > 0);

        // Zoomed far out the vertex markers are past their LOD; the blown-out ones stay.
        renderer.setMapExtent(MapExtent(-50000, -50000, 50000, 50000));
        root.reset(renderer.sync(root.release()));
        QCOMPARE(redVertices(root.get()), near);

        mesh.setBlownOutNodes({}, true);
        root.reset(renderer.sync(root.release()));
        QCOMPARE(redVertices(root.get()), 0);
    }

    /** @brief The sidecar's lid dataset reads per frame, directly and through the source. */
    void sidecarReportsTheBlownLidPerFrame()
    {
        openswmmvis::io::Mesh2DH5Reader reader;
        QVERIFY(reader.open(m_h5));
        QStringList nodes;
        int frames = 0;
        QVERIFY2(reader.readCouplingNodeLidNodes(nodes, frames), qPrintable(reader.lastError()));
        QCOMPARE(nodes, QStringList{kNode});
        QVERIFY(frames > 2);
        std::vector<int> codes;
        QVERIFY(!reader.readCouplingNodeLidStatesAt(frames, codes));
        QVERIFY(!reader.readCouplingNodeLidStatesAt(-1, codes));

        HDF5Mesh2DSource source;
        QVERIFY(source.open(m_h5));
        QCOMPARE(source.timeCount(), frames);
        QStringList blown;
        int blownCount = 0, lastBlown = -1;
        for (int t = 0; t < frames; ++t) {
            QVERIFY(reader.readCouplingNodeLidStatesAt(t, codes));
            QCOMPARE(int(codes.size()), 1);
            QVERIFY(codes[0] == 1 || codes[0] == 2);
            QVERIFY(source.readBlownOutLidsAt(t, blown));
            QCOMPARE(blown.contains(kNode), codes[0] == 2);
            QCOMPARE(blown.size(), codes[0] == 2 ? 1 : 0);
            if (codes[0] == 2) {
                ++blownCount;
                lastBlown = t;
            }
        }
        // Blown out for the 30 min BLOWOUT_DURATION (60 frames at 30 s), then capped.
        QVERIFY2(blownCount >= 55 && blownCount <= 61, qPrintable(QString::number(blownCount)));
        QVERIFY(lastBlown + 1 < frames);
        QVERIFY(reader.readCouplingNodeLidStatesAt(frames - 1, codes));
        QCOMPARE(codes[0], 1);
    }

    /** @brief C-8 (2026-12-24): asked before a frame is
     *  shown (frame -1), a run with sealed lids reports
     *  them, none blown, without an HDF5 read, so the
     *  open's activation never waits while the scene
     *  build holds the lock. */
    void aFrameNotShownReadsNoLidStates()
    {
        HDF5Mesh2DSource source;
        QVERIFY(source.open(m_h5));
        std::atomic<bool> held{false};
        std::thread holder([&] {
            const openswmmvis::io::Hdf5Lock lock(openswmmvis::io::hdf5Mutex());
            held = true;
            std::this_thread::sleep_for(std::chrono::seconds(3));
        });
        while (!held)
            std::this_thread::yield();
        QElapsedTimer clock;
        clock.start();
        QStringList blown{QStringLiteral("stale")};
        const bool lids = source.readBlownOutLidsAt(-1, blown);
        const qint64 waited = clock.elapsed();
        holder.join(); // before any check
        QVERIFY2(waited < 1000, qPrintable(QStringLiteral("waited %1 ms").arg(waited)));
        QVERIFY(lids); // this run has sealed lids
        QVERIFY(blown.isEmpty());
    }

    /** @brief A sidecar without sealed lids reports none. */
    void sidecarWithoutSealedLidsReportsNone()
    {
        const QString inp = deckIn(QStringLiteral("no_sealed_lid"));
        QVERIFY(!inp.isEmpty());
        QFile f(inp);
        QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
        QString text = QString::fromUtf8(f.readAll());
        f.close();
        const QString row = QStringLiteral("J_MH    99.0  1.0  0  0.5  0");
        QVERIFY(text.contains(row));
        text.replace(row, QStringLiteral("J_MH    99.0  1.0  0  0    0"));
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
        f.write(text.toUtf8());
        f.close();
        const QString dir = QFileInfo(inp).absolutePath();
        QCOMPARE(swmm_engine_run(inp.toUtf8().constData(),
                                 (dir + "/coupling_structures.rpt").toUtf8().constData(),
                                 (dir + "/coupling_structures.out").toUtf8().constData(), nullptr),
                 SWMM_OK);
        HDF5Mesh2DSource source;
        QVERIFY(source.open(dir + "/coupling_structures.2d.h5"));
        QStringList blown{QStringLiteral("stale")};
        QVERIFY(!source.readBlownOutLidsAt(0, blown));
        QVERIFY(blown.isEmpty());
    }

    /** @brief Live ticks carry their blown lids; thinning and out-of-range reads stay sane. */
    void engineSourceKeepsBlownLidsWithTheirTick()
    {
        EngineMesh2DSource src({0, 10, 10}, {0, 0, 10}, {0, 0, 0},
                               std::vector<std::array<int, 3>>{{0, 1, 2}});
        QStringList blown{QStringLiteral("stale")};
        QVERIFY(!src.readBlownOutLidsAt(0, blown));
        QVERIFY(blown.isEmpty());
        const QDateTime t0(QDate(2024, 1, 1), QTime(0, 0), QTimeZone::UTC);
        src.pushDepths({0.0f}, t0, 0.0);
        src.pushBlownOutLids({}, t0, 0.0); // same tick
        src.pushDepths({0.1f}, t0.addSecs(30), 30.0);
        src.pushBlownOutLids({kNode}, t0.addSecs(30), 30.0);
        QCOMPARE(src.timeCount(), 2);
        QVERIFY(src.readBlownOutLidsAt(0, blown));
        QVERIFY(blown.isEmpty());
        QVERIFY(src.readBlownOutLidsAt(1, blown));
        QCOMPARE(blown, QStringList{kNode});
        QVERIFY(src.readBlownOutLidsAt(5, blown));
        QVERIFY(blown.isEmpty());
    }

    /** @brief The runner polls the lid states each tick and names the blown-out lids. */
    void runnerReportsBlownLidsEachTick()
    {
        const QString inp = deckIn(QStringLiteral("live"));
        QVERIFY(!inp.isEmpty());
        const QString dir = QFileInfo(inp).absolutePath();
        auto *prefs = PreferencesManager::instance();
        const int tickBefore = prefs->progressTickMs();
        prefs->setProgressTickMs(50);
        const auto restore = qScopeGuard([&] { prefs->setProgressTickMs(tickBefore); });
        auto *runner = new SimulationRunner(
            3, QStringLiteral("blowout"), inp, dir + "/coupling_structures.rpt",
            dir + "/coupling_structures.out", QStringLiteral("6.0.0"), this);
        int ticks = 0, blownTicks = 0;
        QStringList lastBlown;
        connect(runner, &SimulationRunner::twoDLidStatesAvailable, this,
                [&](int job, QStringList blown, QDateTime, double) {
                    QCOMPARE(job, 3);
                    ++ticks;
                    if (blown.contains(kNode))
                        ++blownTicks;
                    lastBlown = blown;
                });
        QSignalSpy finished(runner, &SimulationRunner::finished);
        runner->start();
        QVERIFY(finished.wait(60000) || finished.count() == 1);
        QVERIFY(finished.first().at(1).toBool());
        QCoreApplication::processEvents();
        QVERIFY(ticks > 0);
        QVERIFY(blownTicks > 0);
        QCOMPARE(lastBlown, QStringList{kNode});
    }

    /** @brief The project window marks the mesh from the active 2D results' shown frame. */
    void projectWindowFollowsTheShownFrame()
    {
        const QString inp = deckIn(QStringLiteral("project"), true);
        QVERIFY(!inp.isEmpty());
        auto app = std::make_unique<SWMMVis>();
        const auto cleanup = qScopeGuard([&] {
            for (auto *project : app->findChildren<SWMMVisProjectWindow *>()) {
                project->setHasChanges(false);
                project->close();
            }
            app.reset();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            QThreadPool::globalInstance()->waitForDone();
        });
        app->resize(1000, 700);
        app->show();
        QVERIFY(QMetaObject::invokeMethod(app.get(), "onOpenProject", Qt::DirectConnection,
                                          Q_ARG(QString, inp)));
        auto *area = app->findChild<QMdiArea *>();
        QVERIFY(area);
        QPointer<SWMMVisProjectWindow> project;
        QTRY_VERIFY_WITH_TIMEOUT(
            (project = qobject_cast<SWMMVisProjectWindow *>(area->activeSubWindow())) &&
                project->modelLayer() && project->modelLayer()->engine(),
            10000);
        project->setHasChanges(false);

        auto *mesh = new SWMM2DMeshLayer(geometry(), QStringLiteral("blowout.2dm"));
        project->canvas()->addLayer(mesh, false);
        QVERIFY(mesh->blownOutNodes().isEmpty());
        QVERIFY(!mesh->coupledNodeSublayer()->sealedLidsPresent());

        const QList<int> blownAt = blownFrames();
        QVERIFY(!blownAt.isEmpty());
        auto source = std::make_unique<HDF5Mesh2DSource>();
        QVERIFY(source->open(m_h5));
        const int frames = source->timeCount();
        QVERIFY(!blownAt.contains(frames - 1));
        auto *water = new SWMM2DResultsLayer;
        water->setAsyncSurface(false);
        water->setSource(std::move(source));
        project->canvas()->addLayer(water, false);
        project->setActive2DResultsLayer(water);
        water->setCurrentTimeIndex(frames - 1); // capped
        QTRY_VERIFY(mesh->coupledNodeSublayer()->sealedLidsPresent());
        QTRY_COMPARE(water->currentTimeIndex(), frames - 1);
        QVERIFY(mesh->blownOutNodes().isEmpty());

        water->setCurrentTimeIndex(blownAt.first());
        QTRY_COMPARE(mesh->blownOutNodes(), QSet<QString>{kNode});
        water->setCurrentTimeIndex(frames - 1);
        QTRY_VERIFY(mesh->blownOutNodes().isEmpty());
        water->setCurrentTimeIndex(blownAt.last());
        QTRY_COMPARE(mesh->blownOutNodes(), QSet<QString>{kNode});

        // A mesh layer added later picks up the shown frame.
        auto *late = new SWMM2DMeshLayer(geometry(), QStringLiteral("late.2dm"));
        project->canvas()->addLayer(late, false);
        QTRY_COMPARE(late->blownOutNodes(), QSet<QString>{kNode});

        // No active 2D results: no markers, no legend row.
        project->setActive2DResultsLayer(nullptr);
        QTRY_VERIFY(mesh->blownOutNodes().isEmpty());
        QVERIFY(!mesh->coupledNodeSublayer()->sealedLidsPresent());
    }
};

/** @brief Start QtTest with native extension discovery disabled. */
int main(int argc, char **argv)
{
    QList<QByteArray> storage;
    for (int i = 0; i < argc; ++i)
        storage.append(argv[i]);
    storage.append("--no-extensions");
    QList<char *> applicationArguments;
    for (auto &value : storage)
        applicationArguments.append(value.data());
    applicationArguments.append(nullptr);
    int applicationCount = storage.size();
    QApplication application(applicationCount, applicationArguments.data());
    TestCoupledNodeBlowoutMarker test;
    return QTest::qExec(&test, argc, argv);
}
#include "test_coupled_node_blowout_marker.moc"
