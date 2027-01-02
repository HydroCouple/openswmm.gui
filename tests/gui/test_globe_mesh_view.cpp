/**
 * @file      test_globe_mesh_view.cpp
 * @brief     3D globe viewer P5.3/P5.4: a 2D results layer in a real project window's 3D view.
 * @details   A project window on globe3d_mesh/mesh2d.inp (EPSG:32632, written by
 *            tests/tools/make_synthetic_2d_project.py) with the 3D Scene shown, and the synthetic
 *            800-cell results file added as a 2D results layer, as the app adds one. Offscreen
 *            the scene does not render, so the cases read what the view hands the scene item:
 *            - the mesh appears: the view builds the mesh snapshot (800 cells, a skirt), its
 *              colors at the layer's current time; owner 2026-12-08: alone the results color
 *              their wet cells only; a mesh layer's fill under them colors every cell (P5.5,
 *              R2); its cell row hidden, the dry cells show nothing again. Owner 2026-12-10: no
 *              terrain mask under the mesh in any placement (at its bed the terrain stays as it
 *              is, so the bed's differences from it show);
 *            - a step recolors: a change of the current time replaces the colors and keeps the
 *              mesh snapshot (R3);
 *            - hiding the layer removes the mesh and its colors; showing it brings them back;
 *            - P5.4 (R8): the surface names the cell under a pixel; a tilted pick iterates to
 *              the cell's own bed; the Identify tool names the cell and its depth, in 3D and 2D.
 *              Owner 2026-12-08: the general Select tool selects no cell (the mesh has its own
 *              selection tools); a mesh selection made with those shows in the view's flags and
 *              stays through the Select tool's clicks on cells and on bare ground.
 *            - P5.5 (R2): a 2D mesh layer of the same cells alone is drawn from its own geometry,
 *              cell row and edge row; results over it take the mesh with its fill under their
 *              dry cells; hiding the results brings the mesh layer back; hiding it removes the
 *              mesh.
 *            - Owner 2026-12-08 ("I want an exhaustive check to make sure each rendered layer can be
 *              toggled on or off"): every checkable row of the layer tree (categories, layers,
 *              kinds, sublayer rows, display rows), toggled and back, changes what the 2D map's
 *              renderers build (offscreen, no window: scene-graph content, not pixels) and what
 *              the 3D view hands its scene, and toggling back restores both exactly; rows whose
 *              3D display is still to be built (sub-plan P5.6, P5.8) are named, not skipped; with
 *              every row of the results off and the mesh layer hidden, neither view draws any
 *              of the results. Tables in tests/output/globe3d/p5/rows.
 *            - P5.8a: the results' "Mesh Vertices" row and the mesh layer's vertex rows draw
 *              markers at the vertices the view sees once the cells are large on the screen
 *              (2D's gate, at the view's scale); each row adds or removes its own; the scene item
 *              holds what the view built.
 *            - P5.8b: the velocity row's arrows show with its Arrows display on and go with it or
 *              the row; a step and a settled camera rebuild them; the scene item holds them.
 *            - Scalability S5a: a first display reads the layer's topology once for the cells
 *              and their locator.
 *            Fixtures go to tests/output/globe3d/p5/view.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "layers/scenesurface.h"
#include "layers/swmm2dmeshlayer.h"
#include "layers/swmm2dresultslayer.h"
#include "layers/swmmmodellayer.h"
#include "layers/xyztilelayer.h"
#include "map/imapsurface.h"
#include "map/mapcanvas.h"
#include "map/flowparticlenode.h"
#include "map/mapextent.h"
#include "map/spatialreferencesystem.h"
#include "map/swmm2dmeshqsgrenderer.h"
#include "map/swmm2dresultsqsgrenderer.h"
#include "map/swmmlayerqsgrenderer.h"
#include "map/tools/maptoolidentify.h"
#include "map/tools/maptoolmeshselectedge.h"
#include "map/tools/maptoolmeshselectvertex.h"
#include "map/tools/maptoolpick2dcells.h"
#include "mesh/meshcellgeom.h"
#include "mesh/meshobjectref.h"
#include "particletrace_fixture.h"
#include "project/openswmmvisworkspace.h"
#include "render/isublayer.h"
#include "render/sublayers/isolinesublayer.h"
#include "render/sublayers/coupledcellsublayer.h"
#include "render/sublayers/couplednodesublayer.h"
#include "render/sublayers/groundwatermarkersublayer.h"
#include "render/sublayers/meshbcsublayer.h"
#include "render/sublayers/meshedgesublayer.h"
#include "render/sublayers/meshnodesublayer.h"
#include "render/sublayers/resultscalarsublayer.h"
#include "render/sublayers/resultvectorsublayer.h"
#include "render/sublayers/scalarfillsublayer.h"
#include "render/sublayers/watersurfacesublayer.h"
#include "render/sublayers/groundwatertablesublayer.h"
#include "render/sublayerstyle.h"
#include "scene/basemaptilesource.h"
#include "scene/geoframe.h"
#include "scene/globesceneitem.h"
#include "scene/heightfield.h"
#include "scene/globeview.h"
#include "scene/meshlabels.h"
#include "scene/meshsnapshot.h"
#include "scene/networksnapshot.h"
#include "scene/scenecameramodel.h"
#include "scene/sceneoverlaywidget.h"
#include "scene/terraindisplaymodel.h"
#include "scene/meshlocator.h"
#include "scene/terraintilesource.h"
#include "scene/tilepyramid.h"
#include "selection/selectionmanager.h"
#include "ui/panels/layertreepanel.h"
#include "swmmvisprojectwindow.h"

#include <QCoreApplication>
#include <QDir>
#include <hdf5.h>
#include <cpl_conv.h>
#include <gdal_priv.h>
#include <ogr_spatialref.h>
#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QMetaProperty>
#include <QMouseEvent>
#include <QPersistentModelIndex>
#include <QPromise>
#include <QRegularExpression>
#include <QSGFlatColorMaterial>
#include <QSGGeometryNode>
#include <QSGOpacityNode>
#include <QScopeGuard>
#include <QSemaphore>
#include <QSettings>
#include <QTest>
#include <QTextStream>
#include <QThread>
#include <QThreadPool>
#include <QTimer>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <thread>
#include <vector>

using namespace openswmmvis::scene;

namespace
{

constexpr int kCells = 800; ///< make_synthetic_2d_project.py --side 20.
constexpr int kWetTime = 5; ///< The fixture's last frame: 70 % of the cells are wet.
constexpr double kDepthTolerance = 1e-5;
constexpr double kNearRange = 30.0; ///< P5.8a: meters; the 2 m cells pass 2D's marker gate.

QString fixture(const QString &name)
{
    return QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")))
        .filePath(QStringLiteral("globe3d_mesh/") + name);
}

/*! \brief The fixture with an aquifer's water table added: half a metre under each cell's bed,
 *         rising 0.1 m a report. Written to tests/output/globe3d/p5/groundwater_table. */
QString fixtureWithWaterTable()
{
    const QString dir = QStringLiteral(SWMMVIS_GLOBE_TEST_OUTPUT "/groundwater_table");
    QDir().mkpath(dir);
    const QString path = dir + QStringLiteral("/mesh2d_water_table.2d.h5");
    QFile::remove(path);
    if (!QFile::copy(fixture(QStringLiteral("mesh2d.2d.h5")), path))
        return {};
    QFile(path).setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ReadGroup |
                               QFile::ReadOther);
    const hid_t file = H5Fopen(path.toUtf8().constData(), H5F_ACC_RDWR, H5P_DEFAULT);
    if (file < 0)
        return {};
    const auto cleanup = qScopeGuard([&] { H5Fclose(file); });
    std::vector<double> bed(kCells, 0.0);
    {
        const hid_t z = H5Dopen2(file, "Mesh2_face_z", H5P_DEFAULT);
        if (z < 0 || H5Dread(z, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, bed.data()) < 0)
            return {};
        H5Dclose(z);
    }
    hsize_t reports = 0;
    {
        const hid_t time = H5Dopen2(file, "time", H5P_DEFAULT);
        const hid_t space = H5Dget_space(time);
        H5Sget_simple_extent_dims(space, &reports, nullptr);
        H5Sclose(space);
        H5Dclose(time);
    }
    if (reports == 0)
        return {};
    std::vector<double> table(std::size_t(reports) * kCells);
    for (hsize_t t = 0; t < reports; ++t)
        for (int c = 0; c < kCells; ++c)
            table[std::size_t(t) * kCells + c] = bed[c] - 0.5 + 0.1 * double(t);
    const hsize_t dims[2] = {reports, hsize_t(kCells)};
    const hid_t space = H5Screate_simple(2, dims, nullptr);
    const hid_t data = H5Dcreate2(file, "Mesh2_face_gw_table_elev", H5T_NATIVE_DOUBLE, space,
                                  H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
    H5Dwrite(data, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, table.data());
    const hid_t text = H5Tcopy(H5T_C_S1);
    H5Tset_size(text, 2);
    const hid_t scalar = H5Screate(H5S_SCALAR);
    const hid_t units = H5Acreate2(data, "units", text, scalar, H5P_DEFAULT, H5P_DEFAULT);
    H5Awrite(units, text, "m");
    H5Aclose(units);
    H5Sclose(scalar);
    H5Tclose(text);
    H5Dclose(data);
    H5Sclose(space);
    return path;
}

/*! \brief Owner 2026-12-10: the imagery never holds a terrain mask for the mesh: at its bed the
 *         terrain stays as it is (the bed's differences from it show); on the ground the decal
 *         paints the cells onto it. */
bool hasMask(const GlobeView &globe)
{
    const QList<BasemapTileSource::Layer> layers = globe.imagery()->layers();
    return std::any_of(layers.cbegin(), layers.cend(),
                       [](const BasemapTileSource::Layer &layer) { return layer.mask; });
}

/*! \brief A shown project window on mesh2d.inp with the 3D Scene and its 2D results layer. */
struct Harness {
    OpenSWMMVisWorkspace *ws = nullptr;
    SWMMVisProjectWindow *window = nullptr;
    MapCanvas *canvas = nullptr;
    GlobeView *globe = nullptr;
    SWMM2DResultsLayer *results = nullptr;
    SWMM2DMeshLayer *meshLayer = nullptr;

    bool open()
    {
        ws = OpenSWMMVisWorkspace::newInstance(QString(), nullptr);
        window = new SWMMVisProjectWindow(ws, fixture(QStringLiteral("mesh2d.inp")), nullptr);
        QList<QString> warnings, errors;
        if (!window->loadModel(warnings, errors))
            return false;
        window->resize(900, 700);
        window->show();
        if (!QTest::qWaitForWindowExposed(window))
            return false;
        canvas = window->canvas();
        window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Scene3D);
        globe = window->globeView();
        QTest::qWait(50);
        return canvas && window->modelLayer() && globe && globe->frame() &&
               globe->frame()->isGlobe();
    }

    /*! \brief Adds the results file as the app does (SI project: no coordinate scaling); S4:
     *         \p fastAsync in the fast regime off the GUI thread from its first frame, as the
     *         app's layers run (setAsyncSurface) and a small fixture does for the tests. */
    bool addResults(bool fastAsync = false, bool asyncOpen = false,
                    const std::function<void(SWMM2DResultsLayer *)> &beforeSource = {})
    {
        return addResultsFile(fixture(QStringLiteral("mesh2d.2d.h5")), kCells, fastAsync, asyncOpen,
                              beforeSource);
    }

    /*! \brief Adds the 2D results file \p path of \p cells cells as the app does. */
    bool addResultsFile(const QString &path, int cells, bool fastAsync = false,
                        bool asyncOpen = false,
                        const std::function<void(SWMM2DResultsLayer *)> &beforeSource = {})
    {
        auto source = std::make_unique<HDF5Mesh2DSource>();
        if (!source->open(path))
            return false;
        results = new SWMM2DResultsLayer(QStringLiteral("2D Results"), nullptr);
        results->setFallbackCoordinateScale(1.0);
        if (fastAsync) { // before the source: the first frame's key decides the regime
            results->setFastSurfaceCellsForTests(100);
            results->setAsyncSurface(true);
        }
        if (asyncOpen) { // as the application opens a saved run in a window showing the 3D view
            results->setAsyncOpen(true);
            results->setTopologyHandOver(true);
        }
        if (beforeSource)
            beforeSource(results);
        results->setSource(std::move(source));
        if (window->modelLayer() && window->modelLayer()->srs())
            results->setSRS(new SpatialReferenceSystem(*window->modelLayer()->srs(), results),
                            true);
        canvas->addLayer(results, false);
        return QTest::qWaitFor([&] { return results->cellCount() == cells; }, 10000);
    }

    /*! \brief Adds the results file's cells as a 2D mesh layer, as the app adds an .inp's mesh
     *         (in the model's CRS; SI meters). */
    bool addMeshLayer()
    {
        HDF5Mesh2DSource source;
        if (!source.open(fixture(QStringLiteral("mesh2d.2d.h5"))))
            return false;
        std::vector<double> vx;
        std::vector<double> vy;
        std::vector<double> vz;
        std::vector<std::array<int, 4>> cells;
        if (!source.readCells(vx, vy, vz, cells))
            return false;
        mesh::MeshResult result;
        for (std::size_t i = 0; i < vx.size(); ++i) {
            mesh::MeshVertex vertex;
            vertex.xy = QPointF(vx[i], vy[i]);
            vertex.z = vz[i];
            result.vertices.append(vertex);
        }
        for (const auto &cell : cells) {
            mesh::MeshTriangle triangle;
            triangle.v0 = cell[0];
            triangle.v1 = cell[1];
            triangle.v2 = cell[2];
            triangle.v3 = cell[3];
            result.triangles.append(triangle);
        }
        meshLayer = new SWMM2DMeshLayer(std::move(result), QString(), nullptr);
        if (window->modelLayer() && window->modelLayer()->srs())
            meshLayer->setSRS(new SpatialReferenceSystem(*window->modelLayer()->srs(), meshLayer),
                              true);
        canvas->addLayer(meshLayer, false);
        return meshLayer->triangleCount() == kCells;
    }

    /*! \brief Until the view holds a mesh snapshot and its colors. */
    bool waitForMesh()
    {
        return QTest::qWaitFor([&] { return globe->mesh() && globe->meshColors(); }, 10000);
    }

    /*! \brief P5.7d: until the view holds the water and its levels. */
    bool waitForWater()
    {
        return QTest::qWaitFor([&] { return globe->water() && globe->waterLevels(); }, 10000);
    }

    /*! \brief Steps the layer to \p time and waits for that step's colors. */
    bool showTime(int time)
    {
        results->setCurrentTimeIndex(time);
        return QTest::qWaitFor(
            [&] {
                const auto colors = globe->meshColors();
                return colors && colors->time == time;
            },
            5000);
    }

    /*!
     * \brief The first cell at or after \p from that is wet at the current step (its depth over
     *        the layer's dry depth). Phase D (D2): its color may be a display drawn per pixel
     *        over the cells, not the cell's own.
     */
    int wetCellFrom(int from) const
    {
        const int time = results ? results->currentTimeIndex() : -1;
        for (int c = std::max(from, 0); results && results->source() && c < results->cellCount();
             ++c) {
            float depth = 0.0f;
            if (results->source()->readDepthAt(time, c, depth) && depth > results->dryDepth())
                return c;
        }
        return -1;
    }

    /*!
     * \brief Phase D (D2): which cells the 3D view draws on at the current step: their own color,
     *        or a display drawn per pixel over one of their triangles.
     */
    std::vector<bool> drawnCells() const
    {
        const auto colors = globe->meshColors();
        std::vector<bool> drawn(std::size_t(colors ? colors->cellCount : 0), false);
        for (std::size_t c = 0; c < drawn.size(); ++c)
            drawn[c] = (colors->colors[c] >> 24) != 0;
        const auto fields = globe->meshFields();
        if (!fields || !results)
            return drawn;
        const std::vector<int> &cellTris = results->cellTriRange();
        for (std::size_t c = 0; c < drawn.size() && c + 1 < cellTris.size(); ++c)
            for (int t = cellTris[c]; !drawn[c] && t < cellTris[c + 1]; ++t)
                for (const MeshFieldLayer &field : fields->layers) {
                    const auto triangle = std::size_t(t);
                    const bool valued = triangle < field.values.size();
                    const bool set = valued && std::isfinite(field.values[triangle][0]) &&
                                     std::isfinite(field.values[triangle][1]) &&
                                     std::isfinite(field.values[triangle][2]);
                    const bool shows =
                        field.kind == MeshFieldLayer::Kind::Colors
                            ? triangle < field.colors.size() && (field.values.empty() || set) &&
                                  std::any_of(
                                      field.colors[triangle].begin(), field.colors[triangle].end(),
                                      [](QRgb rgb) { return qAlpha(rgb) > 0; })
                            : set;
                    if (shows) {
                        drawn[c] = true;
                        break;
                    }
                }
        return drawn;
    }

    /*! \brief A cell's corners in the canvas CRS (y up). */
    std::vector<QPointF> cornersOf(int cell) const
    {
        std::vector<QPointF> corners;
        for (int v : results->cellVertexIndices()[std::size_t(cell)])
            if (v >= 0)
                corners.emplace_back(results->m_sceneVerts[v].x(), -results->m_sceneVerts[v].y());
        return corners;
    }

    /*! \brief A cell's corner-mean center in the canvas CRS (y up). */
    QPointF centerOf(int cell) const
    {
        QPointF sum;
        const std::vector<QPointF> corners = cornersOf(cell);
        for (const QPointF &p : corners)
            sum += p;
        return sum / double(corners.size());
    }

    /*! \brief A cell's corner-mean bed, SI meters. */
    double bedOf(int cell) const
    {
        double sum = 0.0;
        int n = 0;
        for (int v : results->cellVertexIndices()[std::size_t(cell)])
            if (v >= 0) {
                sum += results->vertexBedElevations()[std::size_t(v)];
                ++n;
            }
        return sum / n;
    }

    /*! \brief A height as the display shows it: exaggerated about the base height (R6). */
    double shown(double height) const
    {
        const TerrainDisplayModel *display = window->terrainDisplay();
        return display->baseHeight() + (height - display->baseHeight()) * display->exaggeration();
    }

    /*! \brief Where a canvas point at a shown height is, in the canvas widget's pixels. */
    std::optional<QPoint> pixelOf(const QPointF &canvasPoint, double height) const
    {
        Vec3d world;
        if (!globe->frame()->canvasToWorld(canvasPoint.x(), canvasPoint.y(), height, world))
            return std::nullopt;
        const std::optional<QPointF> pixel = globe->camera()->view().pixelAt(world);
        if (!pixel)
            return std::nullopt;
        return globe->mapTo(canvas,
                            QPoint(int(std::lround(pixel->x())), int(std::lround(pixel->y()))));
    }

    /*! \brief The pixel of a cell's center at its bed. */
    std::optional<QPoint> pixelOfCell(int cell) const
    {
        return pixelOf(centerOf(cell), shown(bedOf(cell)));
    }

    /*! \brief Looks straight down at a canvas point from \p range. */
    void lookDownAt(const QPointF &canvasPoint, double height, double range) const
    {
        Vec3d target;
        QVERIFY(globe->frame()->canvasToWorld(canvasPoint.x(), canvasPoint.y(), height, target));
        globe->camera()->setMode(SceneCameraModel::Mode::Plan);
        globe->camera()->lookAt(target, range, 0.0, 0.0);
    }

    /*! \brief A click on the widget under \p at (canvas pixels), as Qt delivers it. */
    void clickAt(const QPoint &at, Qt::KeyboardModifiers modifiers = Qt::NoModifier) const
    {
        QWidget *under = canvas->childAt(at);
        QWidget *target = under ? under : canvas;
        QTest::mouseClick(target, Qt::LeftButton, modifiers, target->mapFrom(canvas, at));
    }

    /*! \brief What the surface names under a canvas pixel. */
    std::optional<MapSurfacePick> pickAt(const QPoint &at) const
    {
        return globe->pickFeatureAt(globe->mapFrom(canvas, at));
    }

    ~Harness()
    {
        delete window;
        delete ws;
    }
};

/*! \brief Scalability S5b: every thread of the global pool held until release(), so a job the
 *         view starts waits in the queue while the test changes what it was for (a job of
 *         microseconds may otherwise land within the very pass that started it). */
class PoolHold
{
public:
    PoolHold() = default;
    PoolHold(const PoolHold &) = delete;
    PoolHold &operator=(const PoolHold &) = delete;
    ~PoolHold()
    {
        release();
        m_pool->waitForDone(10000);
    }

    /*! \brief Holds every thread; false if they were not all held within 10 s. */
    bool hold()
    {
        for (int i = 0; i < m_threads; ++i)
            m_pool->start([this] {
                m_held.fetch_add(1);
                m_gate.acquire();
            });
        return QTest::qWaitFor([this] { return m_held.load() == m_threads; }, 10000);
    }

    /*! \brief Lets the threads go (once; any thread). */
    void release()
    {
        if (!m_released.exchange(true))
            m_gate.release(m_threads);
    }

private:
    QThreadPool *m_pool = QThreadPool::globalInstance();
    int m_threads = m_pool->maxThreadCount();
    QSemaphore m_gate;
    std::atomic<int> m_held{0};
    std::atomic<bool> m_released{false};
};

/*!
 * \brief S5e E4 (2026-12-14): the openswmm.render.perf messages logged while it lives (others go
 *        to the handler before it).
 */
class PerfLog
{
public:
    PerfLog()
    {
        s_lines = &m_lines;
        s_previous = qInstallMessageHandler(&PerfLog::handle);
    }
    PerfLog(const PerfLog &) = delete;
    PerfLog &operator=(const PerfLog &) = delete;
    ~PerfLog()
    {
        qInstallMessageHandler(s_previous);
        s_lines = nullptr;
    }

    /*! \brief The lines logged so far that \p pattern matches (anchored at both ends). */
    QList<QRegularExpressionMatch> matching(const QString &pattern) const
    {
        const QRegularExpression re(QRegularExpression::anchoredPattern(pattern));
        QList<QRegularExpressionMatch> out;
        for (const QString &line : m_lines)
            if (const QRegularExpressionMatch m = re.match(line); m.hasMatch())
                out.append(m);
        return out;
    }
    /*! \brief Where the first line \p pattern matches is, -1 for none. */
    qsizetype indexOf(const QString &pattern) const
    {
        const QRegularExpression re(QRegularExpression::anchoredPattern(pattern));
        for (qsizetype i = 0; i < m_lines.size(); ++i)
            if (re.match(m_lines[i]).hasMatch())
                return i;
        return -1;
    }
    const QStringList &lines() const { return m_lines; }

private:
    static void handle(QtMsgType type, const QMessageLogContext &context, const QString &message)
    {
        if (s_lines && context.category && qstrcmp(context.category, "openswmm.render.perf") == 0)
            s_lines->append(message);
        else if (s_previous)
            s_previous(type, context, message);
    }
    QStringList m_lines;
    static inline QStringList *s_lines = nullptr;
    static inline QtMessageHandler s_previous = nullptr;
};

// ---- Owner 2026-12-08: every checkbox in the layer tree turns what it draws on and off ------

class ModelRenderer2D : public SWMMLayerQSGRenderer
{
public:
    QSGNode *sync(QSGNode *old) { return updatePaintNode(old, nullptr); }
};
class ResultsRenderer2D : public SWMM2DResultsQSGRenderer
{
public:
    QSGNode *sync(QSGNode *old) { return updatePaintNode(old, nullptr); }
};
class MeshRenderer2D : public SWMM2DMeshQSGRenderer
{
public:
    QSGNode *sync(QSGNode *old) { return updatePaintNode(old, nullptr); }
};

/*! \brief FNV-1a over 64-bit words. */
struct Fnv {
    quint64 h = 1469598103934665603ull;
    void mix(quint64 v) { h = (h ^ v) * 1099511628211ull; }
    void mix(double v)
    {
        quint64 bits = 0;
        std::memcpy(&bits, &v, sizeof bits);
        mix(bits);
    }
};

/*! \brief Phase D (D2): the displays drawn per pixel over the cells, by content. */
quint64 hashOf(const MeshFieldsSnapshot &fields)
{
    Fnv f;
    f.mix(quint64(fields.triangles));
    for (const MeshFieldLayer &layer : fields.layers) {
        f.mix(quint64(int(layer.kind)));
        f.mix(quint64(qHash(layer.rowId)));
        f.mix(quint64(
            qHashBits(layer.colors.data(), layer.colors.size() * sizeof(std::array<QRgb, 3>))));
        f.mix(quint64(
            qHashBits(layer.values.data(), layer.values.size() * sizeof(std::array<float, 3>))));
        for (double level : layer.levels)
            f.mix(level);
        for (QRgb color : layer.levelColors)
            f.mix(quint64(color));
        for (float width : layer.halfWidths)
            f.mix(double(width));
        f.mix(quint64(layer.belowColor));
        f.mix(layer.cutoff);
        f.mix(layer.lowerLimit);
        f.mix(layer.upperLimit);
    }
    return f.h;
}

/*! \brief P5.8b: the arrows' corners, colors and count. */
quint64 hashOf(const MeshArrowsSnapshot &arrows)
{
    Fnv f;
    for (const MeshArrowChunk &chunk : arrows.chunks)
        f.mix(quint64(
            qHashBits(chunk.vertices.data(), chunk.vertices.size() * sizeof(MeshArrowVertex))));
    f.mix(quint64(arrows.count));
    return f.h;
}

/*!
 * \brief What a scene-graph tree draws: each non-empty geometry node's vertices, indices and
 *        material (a flat color's color), each opacity node's opacity; subtrees under a zero
 *        opacity or blocked draw nothing. The animated streak particles are left out (they move
 *        every frame, and offscreen their worker never settles: Map2D reads the streak pass).
 */
quint64 drawnHash(QSGNode *root)
{
    Fnv f;
    std::vector<QSGNode *> pending{root};
    while (!pending.empty()) {
        QSGNode *node = pending.back();
        pending.pop_back();
        if (!node || node->isSubtreeBlocked())
            continue;
        if (node->type() == QSGNode::OpacityNodeType) {
            const double opacity = static_cast<QSGOpacityNode *>(node)->opacity();
            if (opacity <= 0.0)
                continue;
            f.mix(opacity);
        }
        if (node->type() == QSGNode::GeometryNodeType) {
            auto *g = static_cast<QSGGeometryNode *>(node);
            const QSGGeometry *geo = g->geometry();
            if (geo && geo->vertexCount() > 0) {
                if (!dynamic_cast<FlowParticleNode *>(g)) {
                    f.mix(quint64(geo->vertexCount()));
                    f.mix(quint64(geo->indexCount()));
                    f.mix(quint64(qHashBits(geo->vertexData(), size_t(geo->vertexCount()) *
                                                                   size_t(geo->sizeOfVertex()))));
                    if (geo->indexCount() > 0)
                        f.mix(quint64(qHashBits(geo->indexData(), size_t(geo->indexCount()) *
                                                                      size_t(geo->sizeOfIndex()))));
                    if (auto *flat = dynamic_cast<QSGFlatColorMaterial *>(g->material()))
                        f.mix(quint64(flat->color().rgba()));
                }
            }
        }
        for (QSGNode *c = node->firstChild(); c; c = c->nextSibling())
            pending.push_back(c);
    }
    return f.h;
}

/*! \brief The 2D map's renderers of the model, the results and the mesh layer, driven offscreen
 *         (no window: what each builds, not pixels), each given its layer only while the layer
 *         is shown, as MapCanvas hands them the visible layers. */
struct Map2D {
    ModelRenderer2D model;
    ResultsRenderer2D results;
    MeshRenderer2D mesh;
    QSGNode *modelRoot = nullptr;
    QSGNode *resultsRoot = nullptr;
    QSGNode *meshRoot = nullptr;
    const Harness *harness = nullptr;
    QRectF view;

    struct Drawn {
        quint64 model = 0;
        quint64 results = 0;
        quint64 mesh = 0;
        bool streaks = false; ///< The streak pass runs (the particles need a window to draw).
        bool operator==(const Drawn &) const = default;
    };

    void attach(const Harness &h)
    {
        harness = &h;
        view = h.results->m_sceneBBox;
        const MapExtent extent(view.left(), -view.bottom(), view.right(), -view.top());
        for (QQuickItem *item : std::initializer_list<QQuickItem *>{&model, &results, &mesh}) {
            item->setWidth(800);
            item->setHeight(800);
        }
        model.setMapExtent(extent);
        results.setMapExtent(extent);
        mesh.setMapExtent(extent);
    }

    Drawn draw()
    {
        auto *modelLayer = qobject_cast<SWMMModelLayer *>(harness->window->modelLayer());
        model.setLayer(modelLayer && modelLayer->isVisible() ? modelLayer : nullptr);
        results.setLayer(harness->results->isVisible() ? harness->results : nullptr);
        mesh.setLayer(harness->meshLayer->isVisible() ? harness->meshLayer : nullptr);
        modelRoot = model.sync(modelRoot);
        resultsRoot = results.sync(resultsRoot);
        meshRoot = mesh.sync(meshRoot);
        Drawn d;
        d.model = modelRoot ? drawnHash(modelRoot) : 0;
        d.results = resultsRoot ? drawnHash(resultsRoot) : 0;
        // What the renderer's streak pass reads: the velocity row's, and each vector row's own.
        SWMM2DResultsLayer *layer = harness->results;
        d.streaks = layer->isVisible() && layer->flowStreaksEnabled();
        for (OpenSWMM::Render::ISublayer *sub : layer->sublayers())
            if (auto *row = qobject_cast<OpenSWMM::Render::ResultVectorSublayer *>(sub);
                row && row != layer->velocityResultSublayer())
                d.streaks = d.streaks || (layer->isVisible() && layer->flowStreaksEnabled(row));
        d.mesh = meshRoot ? drawnHash(meshRoot) : 0;
        return d;
    }

    ~Map2D()
    {
        delete modelRoot;
        delete resultsRoot;
        delete meshRoot;
    }
};

/*! \brief Which parts of the 2D map differ. */
QString differs2D(const Map2D::Drawn &a, const Map2D::Drawn &b)
{
    QStringList what;
    if (a.model != b.model)
        what << QStringLiteral("network");
    if (a.results != b.results)
        what << QStringLiteral("results");
    if (a.mesh != b.mesh)
        what << QStringLiteral("mesh");
    if (a.streaks != b.streaks)
        what << QStringLiteral("streaks");
    return what.join(QLatin1Char('+'));
}

/*! \brief What the 3D view hands its scene, by content (rebuilt snapshots of the same content
 *         compare equal). */
struct Scene3D {
    quint64 mesh = 0;     ///< The mesh: cells and skirt sizes.
    quint64 cells = 0;    ///< The cell colors the mesh pass draws and the edges.
    quint64 fields = 0;   ///< Phase D (D2): the displays drawn per pixel over the cells.
    quint64 water = 0;    ///< The water surface, its levels and look.
    quint64 network = 0;  ///< The network's segments, markers and arrows.
    quint64 results = 0;  ///< The 1D results' colors of the network.
    quint64 imagery = 0;  ///< The imagery layers: count, URLs, opacity, the mesh mask.
    quint64 vertices = 0; ///< P5.8a: the vertex markers drawn.
    quint64 arrows = 0;   ///< P5.8b: the velocity arrows drawn.
    bool streaks = false; ///< P5.8c: trails drawn (they move every tick: whether, not which).
    bool operator==(const Scene3D &) const = default;

    static Scene3D of(const GlobeView &globe)
    {
        Scene3D s;
        const GlobeSceneItem *item = globe.sceneItem();
        if (const auto mesh = globe.mesh()) {
            Fnv f;
            f.mix(quint64(mesh->cellCount));
            f.mix(quint64(mesh->vertexCount()));
            f.mix(quint64(mesh->skirt.size()));
            s.mesh = f.h;
        }
        if (const auto colors = item->meshColors()) {
            Fnv f;
            f.mix(quint64(qHashBits(colors->colors.data(), colors->colors.size() * 4)));
            f.mix(colors->edgeWidth);
            f.mix(quint64(colors->edgeColor.isValid() ? colors->edgeColor.rgba() : 0u));
            // C6b: the strokes per edge.
            f.mix(quint64(colors->edgeColors.size()));
            if (!colors->edgeColors.empty())
                f.mix(quint64(qHashBits(colors->edgeColors.data(), colors->edgeColors.size() * 4)));
            if (!colors->edgeWidths.empty())
                f.mix(quint64(qHashBits(colors->edgeWidths.data(), colors->edgeWidths.size() * 4)));
            // S5e E3'(b): the slope rule.
            const MeshColorsSnapshot::SlopeStrokes &slope = colors->slopeStrokes;
            f.mix(quint64(slope.on));
            f.mix(double(slope.split));
            f.mix(quint64(slope.thinColor) << 32 | slope.wideColor);
            f.mix(double(slope.thinWidth));
            f.mix(double(slope.wideWidth));
            s.cells = f.h;
        }
        if (const auto fields = item->meshFields())
            s.fields = hashOf(*fields);
        if (const auto water = item->water()) {
            const WaterLook &look = item->waterLook();
            Fnv f;
            f.mix(quint64(water->vertexCount));
            f.mix(quint64(item->waterLevels() ? 1 : 0));
            for (double v : {look.clarity, look.waves, look.glint, look.shorelineWidth,
                             look.minimumDepth, look.edgeWidth, look.minimumOpacity, look.opacity})
                f.mix(v);
            for (const QColor &c : {look.shallow, look.deep, look.edgeColor})
                f.mix(quint64(c.rgba()));
            f.mix(quint64(look.shoreline ? 1 : 0));
            s.water = f.h;
        }
        if (const auto network = globe.network()) {
            Fnv f;
            for (const NetworkChunk &chunk : network->chunks) {
                f.mix(quint64(chunk.segments.size()));
                f.mix(quint64(chunk.markers.size()));
                f.mix(quint64(chunk.arrows.size()));
            }
            f.mix(quint64(network->features.size()));
            s.network = f.h;
        }
        if (const auto colors = globe.resultColors())
            s.results = quint64(qHashBits(colors->colors.data(), colors->colors.size() * 4)) | 1u;
        {
            Fnv f;
            for (const BasemapTileSource::Layer &layer : globe.imagery()->layers()) {
                f.mix(quint64(layer.mask ? 1 : 2));
                f.mix(quint64(qHash(layer.urlTemplate)));
                f.mix(layer.opacity);
            }
            s.imagery = f.h;
        }
        if (const auto vertices = globe.meshVertices()) {
            Fnv f;
            for (const MeshMarkerChunk &chunk : vertices->chunks)
                f.mix(quint64(
                    qHashBits(chunk.markers.data(), chunk.markers.size() * sizeof(NetworkMarker))));
            f.mix(quint64(vertices->count));
            s.vertices = f.h;
        }
        if (const auto arrows = globe.meshArrows())
            s.arrows = hashOf(*arrows);
        s.streaks = globe.meshStreaks() != nullptr;
        return s;
    }
};

QString differs3D(const Scene3D &a, const Scene3D &b)
{
    QStringList what;
    if (a.mesh != b.mesh)
        what << QStringLiteral("mesh");
    if (a.cells != b.cells)
        what << QStringLiteral("cells");
    if (a.fields != b.fields)
        what << QStringLiteral("fields");
    if (a.water != b.water)
        what << QStringLiteral("water");
    if (a.network != b.network)
        what << QStringLiteral("network");
    if (a.results != b.results)
        what << QStringLiteral("results");
    if (a.imagery != b.imagery)
        what << QStringLiteral("imagery");
    if (a.vertices != b.vertices)
        what << QStringLiteral("vertices");
    if (a.arrows != b.arrows)
        what << QStringLiteral("arrows");
    if (a.streaks != b.streaks)
        what << QStringLiteral("streaks");
    return what.join(QLatin1Char('+'));
}

/*!
 * \brief Phase E (2026-12-09), mesh side: values to write into a row style's property that 2D
 *        draws differently from the current one; none for a type the matrix cannot nudge.
 */
QVariantList meshNudgesFor(const QMetaProperty &property, const QVariant &current)
{
    QVariantList out;
    if (property.isEnumType()) {
        const int value = current.toInt();
        out << (value == 1 ? 2 : 1);
        if (value != 0 && value != 1)
            out << 0;
        return out;
    }
    switch (property.metaType().id()) {
    case QMetaType::Bool:
        out << !current.toBool();
        break;
    case QMetaType::Int:
        // Two steps up as well: a count may read 0 and 1 alike (the Flow Velocity row's class
        // count is a continuous ramp below 2).
        out << current.toInt() + 1 << current.toInt() + 2;
        if (current.toInt() > 0)
            out << current.toInt() - 1;
        break;
    case QMetaType::Double: {
        const double v = current.toDouble();
        for (double candidate : {v + 3.0, 0.5 * v + 0.25, 0.6})
            if (!qFuzzyCompare(candidate + 1.0, v + 1.0))
                out << candidate;
        break;
    }
    case QMetaType::QColor: {
        const QColor v = current.value<QColor>();
        for (const QColor &candidate : {QColor(17, 203, 91), QColor(203, 17, 91)})
            if (candidate != v)
                out << QVariant::fromValue(candidate);
        break;
    }
    case QMetaType::QString:
        out << current.toString() + QLatin1Char('x');
        break;
    default:
        break;
    }
    return out;
}

/*! \brief A property value for the matrix file. */
QString describeValue(const QVariant &value)
{
    switch (value.metaType().id()) {
    case QMetaType::QColor:
        return value.value<QColor>().name(QColor::HexArgb);
    case QMetaType::Double:
        return QString::number(value.toDouble());
    default:
        return value.toString();
    }
}

/*!
 * \brief Why a row style's property (the style's class without its namespace; the row by its
 *        layer and id) changes nothing in the 3D view; empty when it must reach. Named, never
 *        skipped: what 2D does not draw either, what another row draws, and the displays still to
 *        be built (Phase D's P5.6, C6).
 */
QString allowedMeshReason(const QString &layerKind, const QString &rowId, const QString &style,
                          const QString &name)
{
    const bool results = layerKind == QLatin1String("results");
    const bool label =
        name == QLatin1String("showLabels") || name.startsWith(QLatin1String("label"));
    const bool keyed =
        name == QLatin1String("colorByAttribute") || name == QLatin1String("noDataColor") ||
        name == QLatin1String("categoryPalette") || name == QLatin1String("widthByAttribute") ||
        name == QLatin1String("widthMinPx") || name == QLatin1String("widthMaxPx") ||
        name == QLatin1String("sizeByAttribute") || name == QLatin1String("sizeMinPx") ||
        name == QLatin1String("sizeMaxPx");
    if (style == QLatin1String("MeshFillStyle")) {
        if (results)
            return QStringLiteral("owner 2026-12-08: the terrain under the results is the mesh "
                                  "layer's rows alone (this row is in no tree)");
        if (name == QLatin1String("hillshadeStrength"))
            return QStringLiteral("2D hillshade; the 3D terrain shades by Sun and Lighting");
        if (label)
            return QStringLiteral("P5.6 cell labels (Phase D, pending)");
        if (name == QLatin1String("isolines"))
            return QStringLiteral("P5.6 isolines (Phase D, pending)");
        if (name == QLatin1String("filledContours"))
            return QStringLiteral("P5.6 filled contours (Phase D, pending)");
    }
    if (rowId == QLatin1String("results2d.smoothDepthFill"))
        return QStringLiteral("P5.6 smooth fill (Phase D, pending)");
    if (style == QLatin1String("ResultScalarStyle")) {
        if (name == QLatin1String("isolines"))
            return QStringLiteral("P5.6 isolines (Phase D, pending)");
        if (name == QLatin1String("cellLabels"))
            return QStringLiteral("P5.6 cell labels (Phase D, pending)");
        if (name == QLatin1String("classified") || name == QLatin1String("bandCount") ||
            name == QLatin1String("colorRampName") || name == QLatin1String("invertRamp") ||
            name == QLatin1String("lowColor") || name == QLatin1String("highColor") ||
            name == QLatin1String("useCustomRange") || name == QLatin1String("rangeMin") ||
            name == QLatin1String("rangeMax") || name == QLatin1String("missingColor") ||
            name == QLatin1String("waterlessColor") || name == QLatin1String("notApplicableColor"))
            return QStringLiteral("the depth row draws only labels in 2D; its fills are the depth "
                                  "passes' rows (Cell Depth Fill, Depth Contours)");
    }
    if (style == QLatin1String("ScalarFillStyle") && name == QLatin1String("attribute"))
        return QStringLiteral("depth by construction (2D reads the depth frame)");
    if (style == QLatin1String("ContourBandStyle")) {
        if (name == QLatin1String("smoothBands"))
            return QStringLiteral("P5.6 band smoothing (Phase D, pending)");
        if (name == QLatin1String("attribute"))
            return QStringLiteral(
                "2D bands are depth only too (ContourBandStyle::attribute is not read)");
    }
    if (style == QLatin1String("MeshEdgeStyle")) {
        if (name == QLatin1String("dashPattern"))
            return QStringLiteral("the cell shader draws the edges from barycentric distances, "
                                  "which carry no along-edge position for dashes (C6b)");
        // C6b: the slope emphasis reaches on both layers' rows, the attribute keys on the mesh
        // layer's (edgesTakeTheirRowsAttributes, steepEdgesDrawWide).
        if (keyed && results)
            return QStringLiteral("the results layer's edge row has no mesh attributes (2D "
                                  "draws it by slope only)");
    }
    if (style == QLatin1String("MeshNodeStyle") && results && keyed)
        return QStringLiteral(
            "the results layer's vertex row has no mesh attributes (2D draws it uniform)");
    if (style == QLatin1String("IsolineStyle"))
        return QStringLiteral("P5.6 isolines (Phase D, pending)");
    if (style == QLatin1String("GroundwaterTableStyle"))
        return QStringLiteral("the matrix's results carry no water table, so the row draws "
                              "nothing (theGroundwaterTableRowDrawsTheTableIn3D checks its style "
                              "with one)");
    if (style == QLatin1String("WaterSurfaceStyle") && name == QLatin1String("animate"))
        return QStringLiteral("the water clock (animateRunsTheWaterClock)");
    if (style == QLatin1String("ResultVectorStyle") && name == QLatin1String("streaks"))
        return QStringLiteral("P5.8c streaks (theViewDrivesTheStreaks)");
    if (style == QLatin1String("FlowStreakStyle"))
        return QStringLiteral(
            "P5.8c streak style (the peer's streak tests); Scene3D::streaks is whether, not which");
    if (style == QLatin1String("MeshBcStyle"))
        return QStringLiteral("nothing in the fixture");
    if (style == QLatin1String("CoupledNodeStyle") || style == QLatin1String("CoupledCellStyle") ||
        style == QLatin1String("GroundwaterMarkerStyle"))
        return QStringLiteral("nothing in the fixture to draw (no coupling, no groundwater)");
    return {};
}

/*!
 * \brief Phase E: real attribute keys and palette names for a key property (its setter drops an
 *        unknown name, so the generic nudge would change nothing).
 */
QStringList meshKeyCandidates(const QString &style, const QString &name)
{
    if (name == QLatin1String("categoryPalette"))
        return {QStringLiteral("dark24")};
    if (style == QLatin1String("MeshNodeStyle") &&
        (name == QLatin1String("colorByAttribute") || name == QLatin1String("sizeByAttribute")))
        return {QStringLiteral("z")};
    if (style == QLatin1String("MeshFillStyle") && name == QLatin1String("colorByAttribute"))
        return {QStringLiteral("Area")};
    if (style == QLatin1String("MeshEdgeStyle") &&
        (name == QLatin1String("colorByAttribute") || name == QLatin1String("widthByAttribute")))
        return {QStringLiteral("Length")};
    if (style == QLatin1String("ResultVectorStyle") &&
        (name == QLatin1String("sizeKey") || name == QLatin1String("colorKey")))
        return {QStringLiteral("surface:Mesh2_face_depth")};
    return {};
}

/*!
 * \brief Phase E: the settings under which a property counts, as 2D reads them (a classified
 *        scheme for its band count, a custom range for its bounds, the two-color ramp for its
 *        colors, arrows on for their geometry, an attribute key for its no-data color, palette
 *        and size range). The matrix opens the gate, nudges, and closes it again.
 */
QList<QPair<QByteArray, QVariant>> meshGatesFor(const QString &layerKind, const QString &style,
                                                const QString &name)
{
    using Gate = QPair<QByteArray, QVariant>;
    using OpenSWMM::Render::ResultVectorStyle;
    QList<Gate> gates;
    const bool mesh = layerKind == QLatin1String("mesh");
    if (style == QLatin1String("ScalarFillStyle")) {
        if (name == QLatin1String("bandCount"))
            gates << Gate("classified", true);
        else if (name == QLatin1String("rangeMin") || name == QLatin1String("rangeMax"))
            gates << Gate("useCustomRange", true);
        else if (name == QLatin1String("lowColor") || name == QLatin1String("highColor"))
            gates << Gate("colorRampName", QString());
    } else if (style == QLatin1String("ContourBandStyle")) {
        if (name == QLatin1String("rangeMin") || name == QLatin1String("rangeMax") ||
            name == QLatin1String("belowMinColor") || name == QLatin1String("aboveMaxColor"))
            gates << Gate("useCustomRange", true) << Gate("rangeMin", 0.01)
                  << Gate("rangeMax", 0.05);
        else if (name == QLatin1String("lowColor") || name == QLatin1String("highColor"))
            gates << Gate("colorRampName", QString());
    } else if (style == QLatin1String("ResultVectorStyle")) {
        // vectorKey too: another key (an unknown one here) selects another variable's vectors,
        // none for an unknown key, in 2D as in 3D.
        if (name != QLatin1String("arrows") && name != QLatin1String("streaks"))
            gates << Gate("arrows", true);
        if (name == QLatin1String("color"))
            gates << Gate("colorMode", int(ResultVectorStyle::ColorMode::Constant));
        if (name == QLatin1String("colorKey"))
            gates << Gate("colorMode", int(ResultVectorStyle::ColorMode::Scalar));
        if (name == QLatin1String("minLengthPx") || name == QLatin1String("maxLengthPx"))
            gates << Gate("sizeMode", int(ResultVectorStyle::SizeMode::Magnitude));
        if (name == QLatin1String("sizeKey") || name == QLatin1String("sizeUseCustomRange") ||
            name == QLatin1String("sizeRangeMin") || name == QLatin1String("sizeRangeMax"))
            gates << Gate("sizeMode", int(ResultVectorStyle::SizeMode::Scalar));
        if (name == QLatin1String("sizeUseCustomRange") || name == QLatin1String("sizeRangeMin") ||
            name == QLatin1String("sizeRangeMax"))
            gates << Gate("sizeKey", QStringLiteral("surface:Mesh2_face_depth"));
        if (name == QLatin1String("sizeRangeMin") || name == QLatin1String("sizeRangeMax"))
            gates << Gate("sizeUseCustomRange", true);
    } else if (style == QLatin1String("VelocityVectorStyle")) {
        // C6d: the fixture's speeds (to 0.55 m/s) all draw at the 20 px minimum length; the
        // dry-depth cutoff is read in the dense mode only (2D's Pass 4).
        if (name == QLatin1String("glyphLengthScalePxPerMps") ||
            name == QLatin1String("lengthScaling"))
            gates << Gate("glyphLengthMinPx", 0.0);
        else if (name == QLatin1String("color"))
            gates << Gate("colorByMagnitude", false);
        else if (name == QLatin1String("dryDepthCutoff"))
            gates << Gate("glyphSpacingPx", 1.0);
    } else if (mesh && style == QLatin1String("MeshFillStyle")) {
        if (name == QLatin1String("fillColor"))
            gates << Gate("useElevationRamp", false);
        else if (name == QLatin1String("noDataColor"))
            gates << Gate("colorByAttribute", QStringLiteral("tag")); // no cell is tagged here
        else if (name == QLatin1String("categoryPalette"))
            gates << Gate("colorByAttribute", QStringLiteral("Vertices"));
    } else if (mesh && style == QLatin1String("MeshNodeStyle")) {
        if (name == QLatin1String("noDataColor"))
            gates << Gate("colorByAttribute", QStringLiteral("couplingCd")); // no coupling here
        else if (name == QLatin1String("categoryPalette"))
            gates << Gate("colorByAttribute", QStringLiteral("Marker"));
        else if (name == QLatin1String("sizeMinPx") || name == QLatin1String("sizeMaxPx"))
            gates << Gate("sizeByAttribute", QStringLiteral("z"));
    } else if (mesh && style == QLatin1String("MeshEdgeStyle")) {
        // C6b: every edge is a wall here (no stage: the no-data color everywhere); Boundary is
        // the outline's category against the interior's.
        if (name == QLatin1String("noDataColor"))
            gates << Gate("colorByAttribute", QStringLiteral("head"));
        else if (name == QLatin1String("categoryPalette"))
            gates << Gate("colorByAttribute", QStringLiteral("Boundary"));
        else if (name == QLatin1String("widthMinPx") || name == QLatin1String("widthMaxPx"))
            gates << Gate("widthByAttribute", QStringLiteral("Length"));
    }
    return gates;
}

/*! \brief Every checkable row of the tree, depth first, top to bottom. */
std::vector<QPersistentModelIndex> checkableRows(LayerTreeModel *m, const QModelIndex &parent = {})
{
    std::vector<QPersistentModelIndex> out;
    if (m->canFetchMore(parent))
        m->fetchMore(parent);
    for (int r = 0; r < m->rowCount(parent); ++r) {
        const QModelIndex row = m->index(r, 0, parent);
        if (m->flags(row) & Qt::ItemIsUserCheckable)
            out.emplace_back(row);
        const auto below = checkableRows(m, row);
        out.insert(out.end(), below.begin(), below.end());
    }
    return out;
}

/*! \brief A row's label for the report: its parents' names, then its own. */
QString rowPath(const QModelIndex &row)
{
    QStringList names;
    for (QModelIndex at = row; at.isValid(); at = at.parent())
        names.prepend(at.data().toString().trimmed());
    return names.join(QStringLiteral(" / "));
}

/*!
 * \brief Why a row is not expected to change a view, or empty. Named, never skipped:
 *        - a kind with no features, a mesh row with nothing in this fixture (no groundwater, no
 *          coupling);
 *        - the 2D map's labels (text nodes need a window: the cocoa capture);
 *        - the 3D displays still to be built (sub-plan P5.6: contour lines, labels) or not in
 *          P5 (boundary conditions, coupling markers);
 *        - in 3D, one edge row while the other layer's is on: the cells carry one set of edges
 *          (the results' row, else the mesh layer's), so the other row still draws them, as the
 *          other 2D renderer does in 2D;
 *        - a heading whose rows all have a reason.
 */
QString pendingFor(LayerTreeModel *m, const QModelIndex &row, bool in3D)
{
    if (m->isSublayerGroupIndex(row)) {
        QStringList reasons;
        for (int r = 0; r < m->rowCount(row); ++r) {
            const QModelIndex child = m->index(r, 0, row);
            const QString why = pendingFor(m, child, in3D);
            if (why.isEmpty())
                return {};
            if (!reasons.contains(why))
                reasons << why;
        }
        return reasons.join(QStringLiteral(", "));
    }
    if (m->isKindIndex(row) && row.data().toString().trimmed().endsWith(QStringLiteral("(0)")))
        return QStringLiteral("no features");
    const bool display = m->isDisplayIndex(row);
    OpenSWMM::Render::ISublayer *sub =
        display ? m->displayRowSublayer(row) : m->sublayerForIndex(row);
    if (!sub)
        return {};
    if (qobject_cast<OpenSWMM::Render::GroundwaterMarkerSublayer *>(sub) ||
        qobject_cast<OpenSWMM::Render::CoupledCellSublayer *>(sub) ||
        qobject_cast<OpenSWMM::Render::CoupledNodeSublayer *>(sub))
        return QStringLiteral("nothing in the fixture");
    // A result row's display rows sit under it; the row a sublayer row stands for otherwise.
    const QString page =
        display ? m->displayRoutingId(row).section(QLatin1Char('#'), 1) : QString();
    if (!in3D) {
        if (sub->id() == QLatin1String("results2d.waterSurface"))
            return QStringLiteral("3D only");
        if (page == QLatin1String("resultLabelsTab"))
            return QStringLiteral("2D labels need a window");
        return {};
    }
    if (qobject_cast<OpenSWMM::Render::MeshBcSublayer *>(sub))
        return QStringLiteral("nothing in the fixture");
    if (page == QLatin1String("resultContourLinesTab"))
        return QStringLiteral("P5.6 contour lines");
    if (page == QLatin1String("resultLabelsTab"))
        return QStringLiteral("P5.6 labels");
    if (qobject_cast<OpenSWMM::Render::MeshEdgeSublayer *>(sub)) {
        // Another layer's edge row on: it still draws the edges.
        int shown = 0;
        for (const QPersistentModelIndex &other : checkableRows(m))
            if (auto *edges =
                    qobject_cast<OpenSWMM::Render::MeshEdgeSublayer *>(m->sublayerForIndex(other));
                edges && edges != sub && edges->isVisible())
                ++shown;
        if (shown > 0)
            return QStringLiteral("the other layer's edges");
    }
    return {};
}

/*! \brief Owner 2026-12-10: the imagery layers that paint something (not the terrain mask). */
int drawnImageryLayers(const GlobeView &globe)
{
    int drawn = 0;
    for (const BasemapTileSource::Layer &layer : globe.imagery()->layers())
        if (layer.render && !layer.mask)
            ++drawn;
    return drawn;
}

/*!
 * \brief A flat Float32 GeoTIFF in WGS84 at \p ground meters, half a degree each way around
 *        \p canvasPoint (y up), written under the globe test output as \p name; empty when it
 *        cannot be written.
 */
/*! \brief Delivers a left-button mouse event at \p at (the 3D view's pixels) to \p tool. */
void send(OpenSWMMVisMapTool *tool, QEvent::Type type, const QPoint &at)
{
    const Qt::MouseButton button = type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton;
    const Qt::MouseButtons buttons =
        type == QEvent::MouseButtonRelease ? Qt::MouseButtons() : Qt::MouseButtons(Qt::LeftButton);
    QMouseEvent event(type, QPointF(at), QPointF(at), button, buttons, Qt::NoModifier);
    switch (type) {
    case QEvent::MouseButtonPress:
        tool->mousePressEvent(&event);
        break;
    case QEvent::MouseMove:
        tool->mouseMoveEvent(&event);
        break;
    case QEvent::MouseButtonRelease:
        tool->mouseReleaseEvent(&event);
        break;
    default:
        break;
    }
}

/*! \brief A click at \p at (the 3D view's pixels) delivered to \p tool, as the view does. */
void click(OpenSWMMVisMapTool *tool, const QPoint &at)
{
    send(tool, QEvent::MouseButtonPress, at);
    send(tool, QEvent::MouseButtonRelease, at);
}

/*! \brief The names of a selection, for a failure message. */
QString describeSelection(const QSet<SWMMObjectRef> &refs)
{
    QStringList names;
    for (const SWMMObjectRef &ref : refs)
        names << QStringLiteral("%1:%2").arg(int(ref.objectType)).arg(ref.name);
    names.sort();
    return names.isEmpty() ? QStringLiteral("nothing") : names.join(QLatin1String(", "));
}

QString writeFlatDem(const GlobeView &globe, const QPointF &canvasPoint, const QString &name,
                     double ground)
{
    double lon = 0.0;
    double lat = 0.0;
    if (!globe.frame()->canvasToGeodetic(canvasPoint.x(), canvasPoint.y(), lon, lat))
        return {};
    const double west = std::floor(lon) - 0.5;
    const double north = std::ceil(lat) + 0.5;
    const QString path = QStringLiteral(SWMMVIS_GLOBE_TEST_OUTPUT) + QLatin1Char('/') + name;
    GDALAllRegister();
    GDALDriver *driver = GetGDALDriverManager()->GetDriverByName("GTiff");
    if (!driver)
        return {};
    constexpr int kPixels = 400; // 0.005 degrees each
    GDALDataset *ds =
        driver->Create(path.toUtf8().constData(), kPixels, kPixels, 1, GDT_Float32, nullptr);
    if (!ds)
        return {};
    double transform[6] = {west, 2.0 / kPixels, 0.0, north, 0.0, -2.0 / kPixels};
    ds->SetGeoTransform(transform);
    OGRSpatialReference wgs84;
    wgs84.importFromEPSG(4326);
    char *wkt = nullptr;
    wgs84.exportToWkt(&wkt);
    ds->SetProjection(wkt);
    CPLFree(wkt);
    std::vector<float> heights(std::size_t(kPixels) * kPixels, float(ground));
    const CPLErr written = ds->GetRasterBand(1)->RasterIO(
        GF_Write, 0, 0, kPixels, kPixels, heights.data(), kPixels, kPixels, GDT_Float32, 0, 0);
    GDALClose(ds);
    return written == CE_None ? path : QString();
}

} // namespace

class TestGlobeMeshView : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    void theMeshAppearsInTheScene();
    // Scalability S5a (2026-12-12): the cells and their locator read one topology
    void aFirstDisplayReadsTheTopologyOnce();
    // Scalability S5b (2026-12-12): nothing of the cells' geometry built on the GUI thread
    void aFirstDisplayBuildsItsGeometryOffTheGuiThread();
    void theFirstDisplayLogsItsPhases();
    void aPlacementChangedMidBuildIsTheOneShown();
    void aNewSourceMidBuildDropsTheOldCells();
    void aCanvasCrsChangeMidBuildDropsTheOldFrame();
    void aGeometryChangeWaitsForTheViewsRead();
    // D5-O1 (2026-12-23): a saved run's geometry from the topology its worker handed over
    void aSavedRunsGeometryIsBuiltFromItsHandedOverTopology();
    void aSourceReplacedBeforeItsAdoptionShowsTheNewCells();
    void aPlacementChangedBeforeTheAdoptionIsTheOneShown();
    void aViewPassWhileTheLayerBuildsKeepsTheHandedOverGeometry();
    void aStaleHandOverIsNeverShownForTheNextSource();
    void aHandedOverGeometryWaitsForTheLayersFirstFrame();
    // Scalability S5 (2026-12-12): the locator started beside its geometry, not after it
    void theLocatorComesWithItsGeometry();
    void aLocatorStillBuildingIsTheOnePending();
    // Owner 2026-12-12: a view closed while that locator builds waits for it
    void aClosedViewWaitsForTheLocatorBesideItsGeometry_data();
    void aClosedViewWaitsForTheLocatorBesideItsGeometry();
    // Owner 2026-12-13: one locator job of the view's own at a time
    void aNewReliefWaitsForTheLocatorStillBuilding();
    void aStepRecolors();
    void hidingTheLayerRemovesIt();
    void theSelectToolLeavesTheMesh();
    void aBuriedPipeUnderTheMeshIsPicked();
    void aTiltedPickMeetsTheBed();
    void aMeshLayerAloneIsPicked();
    void meshToolsPickTheBedUnderATerrain();
    void imageryFollowsTheGroundToTheMeshBed();
    void identifyNamesTheCell();
    void aMeshLayerAloneIsDrawn();
    // P5.7d
    void theWaterFollowsTheCells();
    void theWaterComesWithItsGeometry();
    void theGeometryLandsBeforeItsWater();
    void aStepChangesTheWaterLevelsOnly();
    void aStepsLevelsLandAfterIt();
    void aReliefChangeKeepsTheLevels();
    void aZoomed2DRegionLeavesThe3DWhole();
    void aSlopeRestyleReachesTheView();
    void theWaterRowStylesAndHidesIt();
    void animateRunsTheWaterClock();
    // P5.7e
    void drawOverTerrainShowsTheTerrainUnderTheWater();
    // P5.8a
    void meshVerticesFollowTheirRows();
    // P5.8b
    void meshArrowsFollowTheirRow();
    // Owner 2026-12-08: every checkbox in the layer tree turns what it draws on and off.
    void everyRowTogglesThe2DMap();
    void everyRowTogglesThe3DView();
    void nothingDrawsWithoutARow();
    // Owner 2026-12-08: the mesh on the terrain (option 1)
    void aTileUnderTheMeshReplacesIt();
    // P5.8c
    void theViewDrivesTheStreaks();
    // Owner 2026-12-10: the mesh on the ground is drawn as geometry (the painted drape blurred)
    void onGroundMeshDrawsAsGeometry();
    void terrainRefinementMovesTheMesh();
    // Owner 2026-12-10: a selection change keeps the colors and the fields (no upload)
    void selectionChangesKeepTheColorsAndFields();
    // Scalability S1 (2026-12-10): what is no part of the geometry builds none
    void anOpacityChangeKeepsTheGeometry();
    void hidingAndShowingKeepsTheGeometry();
    void aBurstOfTilesRebuildsOnlyTheBands();
    void onGroundMeshHasALocator();
    // C-6 M2 (2026-12-25): once the GPU holds the tables the view keeps a slim locator
    void theViewKeepsASlimLocatorOnceItIsUp();
    void theViewKeepsASlimWaterOnceItIsUp(); // C-6 M2 (2026-12-25)
    void aBurstOfTilesRebuildsTheBandsAlone();
    // Scalability S2 (B3, 2026-12-11): the locator is built off the GUI thread
    void theLocatorBuildsOffTheGuiThread();
    void theBandsBuildOffTheGuiThread();
    // Scalability S4 (2026-12-12): the mesh at its bed is drawn by the locator too
    void theViewBuildsTheLocatorAtTheBed();
    void terrainBandsLandingAtTheBedAreDropped();
    void zoomingOutOverATallMeshStaysResponsive();
    void raysToTheResultsBedStayAGridLookup();
    void raysToTheMeshLayersBedStayAGridLookup();
    // Owner 2026-12-11 (I3): the mesh layer's flat fill yields to imagery on the mesh bed
    void theFlatFillYieldsToImageryOnTheBed();
    void imageryLayersLandOnTheirSurfaces();
    // Owner 2026-12-12: imagery above the mesh in the layer tree paints over the mesh
    void imageryAboveTheMeshLayerGoesOverIt();
    void selectedVerticesAndEdgesReachThe3DView();
    // Phase D (owner 2026-12-09, "Paint into drape"; 2026-12-10: drawn over the cells)
    void aSmoothFillDrawsOverTheCellsOnTheGround();
    void meshLabelsFollowTheRows();
    // Phase E (2026-12-09), mesh side: the style matrix of the 2D rows
    void everyMeshRowPropertyReachesThe3DView_data();
    void everyMeshRowPropertyReachesThe3DView();
    // The aquifer's water table as a surface in the 3D view (2026-12-21 profile/groundwater mock)
    void theGroundwaterTableRowIsListedOnlyWithATable();
    void theGroundwaterTableRowDrawsTheTableIn3D();
};

void TestGlobeMeshView::initTestCase()
{
    QVERIFY(QDir().mkpath(QStringLiteral(SWMMVIS_GLOBE_TEST_OUTPUT))); // the terrain files go there
    QCoreApplication::setOrganizationName(QStringLiteral("OpenSWMMGlobeMeshViewTests"));
    QCoreApplication::setApplicationName(QStringLiteral("GlobeMeshView"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                       QStringLiteral(SWMMVIS_GLOBE_TEST_OUTPUT) + QStringLiteral("/settings"));
    QSettings().clear();
}

void TestGlobeMeshView::aFirstDisplayReadsTheTopologyOnce()
{
    // Scalability S5a (2026-12-12): a first display read the layer's topology twice, once for the
    // cells' snapshot and again for the locator's job (each a copy of every array and a hash of
    // every edge: 2 s at 10M cells). The job now takes the snapshot's: one read per geometry.
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY2(h.waitForMesh(), "the view built no mesh for the 2D results layer");
    QTRY_VERIFY2(h.globe->meshLocator(), "no locator for the mesh at its bed");
    QVERIFY(h.globe->meshGeometryBuilds() >= 1);
    QVERIFY(h.globe->meshLocatorBuilds() >= 1);
    QVERIFY2(h.globe->meshTopologyBuilds() == h.globe->meshGeometryBuilds(),
             qPrintable(QStringLiteral("%1 topology reads for %2 geometry builds and %3 locator "
                                       "builds")
                            .arg(h.globe->meshTopologyBuilds())
                            .arg(h.globe->meshGeometryBuilds())
                            .arg(h.globe->meshLocatorBuilds())));
}

void TestGlobeMeshView::aFirstDisplayBuildsItsGeometryOffTheGuiThread()
{
    // Scalability S5b (2026-12-12): at 10M cells the bare geometry took 1.1-2.4 s and the
    // topology read 0.3-0.6 s of the GUI thread at a first display. Both are on workers now: the
    // topology read under the layer's hold (its geometry changes wait for it), the geometry from
    // it; the view adopts the geometry when it lands, then the locator from the same topology.
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY2(h.waitForMesh(), "the view built no mesh for the 2D results layer");
    QTRY_VERIFY2(h.globe->meshLocator(), "no locator for the mesh at its bed");
    QVERIFY2(h.globe->mesh()->ownDepth, "the mesh is not bare at its bed");
    QVERIFY2(h.globe->meshTopologyReadOffGuiThread(), "the topology was read on the GUI thread");
    QVERIFY2(h.globe->meshGeometryBuiltOffGuiThread(), "the geometry was built on the GUI thread");
    QVERIFY2(h.globe->meshLocatorBuiltOffGuiThread(), "the locator was built on the GUI thread");
    QCOMPARE(h.globe->meshTopologyBuilds(), h.globe->meshGeometryBuilds());
}

void TestGlobeMeshView::theFirstDisplayLogsItsPhases()
{
    // Scalability S5e E4 (2026-12-14): a log from another machine (S6) says where a first display
    // or a step spends its time. Under OPENSWMM_RENDER_PERF=1 the view logs when the first
    // display's geometry, locator and water are shown (from the geometry's request), when a
    // step's levels are (from their request), and every pass of its GUI thread with its phases;
    // without the variable, none of these.
    PerfLog log;
    {
        qunsetenv("OPENSWMM_RENDER_PERF");
        Harness h;
        QVERIFY(h.open());
        QVERIFY(h.addResults(true));
        QVERIFY(h.waitForMesh());
        QVERIFY(h.waitForWater());
        QTRY_VERIFY(h.globe->meshLocator());
        // The fast regime: a step keeps the colors (the values on the GPU); its levels show it.
        h.results->setCurrentTimeIndex(1);
        QTRY_VERIFY(h.globe->waterLevels() && h.globe->waterLevels()->time == 1);
        QTest::qWait(50);
        QVERIFY2(log.matching(QStringLiteral("globe (view pass|mesh|water).*")).isEmpty(),
                 qPrintable(QStringLiteral("logged without OPENSWMM_RENDER_PERF: ") +
                            log.lines().join(QLatin1String(" | "))));
    }
    qputenv("OPENSWMM_RENDER_PERF", "1");
    const auto unset = qScopeGuard([] { qunsetenv("OPENSWMM_RENDER_PERF"); });
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults(true));
    QVERIFY(h.waitForMesh());
    QVERIFY(h.waitForWater());
    QTRY_VERIFY(h.globe->meshLocator());
    const QString ms = QStringLiteral("(\\d+\\.\\d{3})");
    const QString geometryLine = QStringLiteral("globe mesh geometry: (\\d+) cells shown ") + ms +
                                 QStringLiteral(" ms after its request");
    const QString locatorLine = QStringLiteral("globe mesh locator: shown ") + ms +
                                QStringLiteral(" ms after the geometry's request");
    const QString waterLine = QStringLiteral("globe water: shown ") + ms +
                              QStringLiteral(" ms after the geometry's request");
    const QString levelsLine = QStringLiteral("globe water levels: step (\\d+) shown ") + ms +
                               QStringLiteral(" ms after its request");
    const QString all = log.lines().join(QLatin1String(" | "));
    const QList<QRegularExpressionMatch> geometry = log.matching(geometryLine);
    QVERIFY2(geometry.size() == 1, qPrintable(QStringLiteral("geometry lines: ") + all));
    QCOMPARE(geometry.front().captured(1).toInt(), kCells);
    QVERIFY2(log.matching(locatorLine).size() == 1,
             qPrintable(QStringLiteral("locator lines: ") + all));
    QTRY_VERIFY2(
        log.matching(waterLine).size() == 1,
        qPrintable(QStringLiteral("water lines: ") + log.lines().join(QLatin1String(" | "))));
    QVERIFY2(log.indexOf(geometryLine) < log.indexOf(locatorLine) &&
                 log.indexOf(geometryLine) < log.indexOf(waterLine),
             "the locator or the water was logged before the geometry");
    // Every pass: its phases sum to at most its time; the passes started and adopted the
    // geometry and built its colors, and a pass published the water.
    const QStringList phases{
        QStringLiteral("bed"),      QStringLiteral("geometry"), QStringLiteral("colors"),
        QStringLiteral("fields"),   QStringLiteral("values"),   QStringLiteral("selection"),
        QStringLiteral("overlays"), QStringLiteral("water"),    QStringLiteral("streaks")};
    QString passLine = QStringLiteral("globe view pass: ") + ms + QStringLiteral(" ms \\(");
    for (qsizetype i = 0; i < phases.size(); ++i)
        passLine += (i ? QStringLiteral(", ") : QString()) + phases[i] + QLatin1Char(' ') + ms;
    passLine += QStringLiteral("\\)");
    const QList<QRegularExpressionMatch> passes = log.matching(passLine);
    QVERIFY2(!passes.isEmpty(), qPrintable(QStringLiteral("no pass lines: ") + all));
    std::vector<double> most(std::size_t(phases.size()), 0.0);
    for (const QRegularExpressionMatch &pass : passes) {
        const double total = pass.captured(1).toDouble();
        double sum = 0.0;
        for (qsizetype i = 0; i < phases.size(); ++i) {
            const double part = pass.captured(int(i) + 2).toDouble();
            sum += part;
            most[std::size_t(i)] = std::max(most[std::size_t(i)], part);
        }
        QVERIFY2(sum <= total + 0.01,
                 qPrintable(QStringLiteral("the phases (%1 ms) exceed the pass (%2 ms): %3")
                                .arg(sum)
                                .arg(total)
                                .arg(pass.captured(0))));
    }
    for (const char *phase : {"geometry", "colors", "water"})
        QVERIFY2(most[std::size_t(phases.indexOf(QLatin1String(phase)))] > 0.0,
                 qPrintable(QStringLiteral("no pass spent time in %1: ").arg(QLatin1String(phase)) +
                            all));
    // A step: its levels are built on a worker and logged when shown.
    h.results->setCurrentTimeIndex(1);
    QTRY_VERIFY2(!log.matching(levelsLine).isEmpty() &&
                     log.matching(levelsLine).back().captured(1).toInt() == 1,
                 qPrintable(QStringLiteral("no levels line for step 1: ") +
                            log.lines().join(QLatin1String(" | "))));
}

void TestGlobeMeshView::aSavedRunsGeometryIsBuiltFromItsHandedOverTopology()
{
    // D5-O1 (2026-12-23): the view starts a saved run's 3D geometry and locator from the topology
    // the layer's worker hands over before its adoption, not from a read of the adopted layer;
    // what it shows is what that read builds.
    std::shared_ptr<const MeshSnapshot> handedMesh;
    std::shared_ptr<const MeshLocatorSnapshot> handedLocator;
    {
        Harness h;
        QVERIFY(h.open());
        quint64 readsAtAdoption = 0;
        bool adopted = false;
        QVERIFY(h.addResults(false, true, [&](SWMM2DResultsLayer *layer) {
            connect(layer, &SWMM2DResultsLayer::sourceChanged, layer, [&] {
                adopted = true;
                readsAtAdoption = h.globe->meshTopologyBuilds();
            });
        }));
        QVERIFY2(h.waitForMesh(), "the view built no mesh for the 2D results layer");
        QTRY_VERIFY2(h.globe->meshLocator(), "no locator for the mesh at its bed");
        QVERIFY(adopted);
        QVERIFY2(h.globe->meshGeometryFromHandOver(),
                 "the geometry was built from a read of the layer");
        QCOMPARE(h.globe->meshTopologyBuilds(), readsAtAdoption); // none after the adoption
        handedMesh = h.globe->mesh();
        handedLocator = h.globe->meshLocator();
    }
    // The same run opened as before (the scene built inside setSource, the topology read).
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY2(h.waitForMesh(), "the view built no mesh for the 2D results layer");
    QTRY_VERIFY2(h.globe->meshLocator(), "no locator for the mesh at its bed");
    QVERIFY(!h.globe->meshGeometryFromHandOver());
    const MeshSnapshot &mesh = *h.globe->mesh();
    QCOMPARE(handedMesh->cellCount, mesh.cellCount);
    QVERIFY(handedMesh->edgeSlopes == mesh.edgeSlopes);
    const MeshLocatorSnapshot &locator = *h.globe->meshLocator();
    QCOMPARE(handedLocator->originX, locator.originX);
    QCOMPARE(handedLocator->originY, locator.originY);
    QVERIFY(handedLocator->leafVertexXY == locator.leafVertexXY);
    QVERIFY(handedLocator->seamPoints == locator.seamPoints);
    QVERIFY(handedLocator->triangleWords == locator.triangleWords);
    QVERIFY(handedLocator->bins == locator.bins);
    QVERIFY(handedLocator->candidates == locator.candidates);
    QVERIFY(handedLocator->leafTables == locator.leafTables);
    QCOMPARE(handedLocator->leaves.size(), locator.leaves.size());
    QCOMPARE(handedLocator->gpuBytes(), locator.gpuBytes());
}

void TestGlobeMeshView::aSourceReplacedBeforeItsAdoptionShowsTheNewCells()
{
    // D5-O1 (2026-12-23): a geometry started from a handed-over topology whose source is replaced
    // before the adoption is dropped; the view shows the new source's cells, and closes cleanly
    // with the dropped job's work done.
    const QString regional =
        QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")))
            .filePath(QStringLiteral("globe3d_mesh_regional/mesh2d.2d.h5"));
    {
        Harness h;
        QVERIFY(h.open());
        bool replaced = false;
        QVERIFY(h.addResultsFile(regional, kCells, false, true, [&](SWMM2DResultsLayer *layer) {
            connect(layer, &SWMM2DResultsLayer::topologyHandedOver, layer, [&, layer] {
                if (replaced)
                    return;
                replaced = true;
                // Queued: after the view's own slot has started the geometry from the hand-over.
                QTimer::singleShot(0, layer, [layer] {
                    auto next = std::make_unique<HDF5Mesh2DSource>();
                    if (next->open(fixture(QStringLiteral("mesh2d.2d.h5"))))
                        layer->setSource(std::move(next));
                });
            });
        }));
        QVERIFY(replaced);
        QTRY_VERIFY2(h.globe->mesh() && h.globe->mesh()->cellCount == kCells,
                     "the view does not show the new source's cells");
        QTRY_VERIFY2(h.globe->meshLocator(), "no locator for the new cells");
        QCOMPARE(h.globe->meshLocator()->geomRevision, h.results->geomRevision());
    } // the window closes: the dropped job is waited for
}

void TestGlobeMeshView::aPlacementChangedBeforeTheAdoptionIsTheOneShown()
{
    // D5-O1 (2026-12-23): the exaggeration changed between the hand-over and the adoption: the
    // geometry started from the hand-over is for the older placement and is not shown; the one
    // shown is the latest placement's.
    Harness h;
    QVERIFY(h.open());
    TerrainDisplayModel *display = h.window->terrainDisplay();
    const double exaggeration = display->display().exaggeration;
    bool changed = false;
    QVERIFY(h.addResults(false, true, [&](SWMM2DResultsLayer *layer) {
        // After the view's own slot: the view connects to the layer first, when it is added.
        connect(h.canvas, &MapCanvas::layerAdded, layer, [&, layer](OpenSWMMVisLayer *added) {
            if (added != layer)
                return;
            connect(layer, &SWMM2DResultsLayer::topologyHandedOver, layer, [&] {
                if (changed)
                    return;
                changed = true;
                display->setExaggeration(exaggeration + 2.0); // before the adoption (queued)
            });
        });
    }));
    QVERIFY(changed);
    QVERIFY2(h.waitForMesh(), "the view built no mesh for the 2D results layer");
    const auto fresh = buildMeshSnapshot(meshTopology(*h.results), *h.globe->frame(),
                                         &h.globe->heightField(), MeshGroundGeometry::Locator);
    QVERIFY(fresh);
    QTRY_VERIFY2(h.globe->mesh() && h.globe->mesh()->meanHeight == fresh->meanHeight,
                 "the geometry shown is the older placement's");
    QVERIFY2(!h.globe->meshGeometryFromHandOver(),
             "the geometry built for the older placement was adopted");
}

void TestGlobeMeshView::aViewPassWhileTheLayerBuildsKeepsTheHandedOverGeometry()
{
    // D5-O1 (2026-12-23): between the hand-over and the adoption the view's passes see the
    // still-empty layer, with its own placement (no bed yet: the plane's kind). They leave the
    // geometry started from the hand-over, which the adoption then shows (such a pass dropped
    // it once, whenever it came after the hand-over).
    Harness h;
    QVERIFY(h.open());
    TerrainDisplayModel *display = h.window->terrainDisplay();
    QPromise<void> gate;
    gate.start();
    const auto release = qScopeGuard([&] {
        if (!gate.future().isFinished())
            gate.finish();
    });
    bool passed = false;
    quint64 readsAtAdoption = 0;
    QVERIFY(h.addResults(false, true, [&](SWMM2DResultsLayer *layer) {
        layer->holdSceneBuildAtHandOverForTests(gate.future());
        connect(layer, &SWMM2DResultsLayer::sourceChanged, layer,
                [&] { readsAtAdoption = h.globe->meshTopologyBuilds(); });
        // After the view's own slot: the view connects to the layer first, when it is added.
        connect(h.canvas, &MapCanvas::layerAdded, layer, [&, layer](OpenSWMMVisLayer *added) {
            if (added != layer)
                return;
            connect(layer, &SWMM2DResultsLayer::topologyHandedOver, layer, [&] {
                display->setSurfaceColor(QColor(10, 20, 30)); // a view pass; the mesh's
                                                              // placement unchanged
                QTest::qWait(200); // it runs while the build waits at its hand-over point
                passed = true;
                gate.finish();
            });
        });
    }));
    QVERIFY(passed);
    QVERIFY2(h.waitForMesh(), "the view built no mesh for the 2D results layer");
    QTRY_VERIFY2(h.globe->meshLocator(), "no locator for the mesh at its bed");
    QVERIFY2(h.globe->meshGeometryFromHandOver(),
             "a pass while the layer built dropped the handed-over geometry");
    QCOMPARE(h.globe->meshTopologyBuilds(), readsAtAdoption); // none after the adoption
}

void TestGlobeMeshView::aStaleHandOverIsNeverShownForTheNextSource()
{
    // D5-O1 (2026-12-23): a source replaced after its hand-over and before its adoption leaves
    // the geometry started from it unwanted. Cleared for the new source, the layer reaches the
    // revision the old build had reserved; a view pass then (the new source hands nothing over,
    // and its build waits) must not show the old cells. With the plane as the Ground, the
    // empty layer and the old build have one placement (both beds lie above the network's
    // datum), so only the launch tells them apart. The plane is chosen once the layer is added:
    // the document's first mesh moves the Ground from the plane to its bed.
    const QString regional =
        QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")))
            .filePath(QStringLiteral("globe3d_mesh_regional/mesh2d.2d.h5"));
    Harness h;
    QVERIFY(h.open());
    TerrainDisplayModel *display = h.window->terrainDisplay();
    QPromise<void> gate;
    gate.start();
    const auto release = qScopeGuard([&] {
        if (!gate.future().isFinished())
            gate.finish();
    });
    bool replaced = false;
    bool planeAtHandOver = false;
    bool oldCellsShown = false;
    QVERIFY(h.addResultsFile(regional, kCells, false, true, [&](SWMM2DResultsLayer *layer) {
        // After the view's own slot: the view connects to the layer first, when it is added.
        connect(h.canvas, &MapCanvas::layerAdded, layer, [&, layer](OpenSWMMVisLayer *added) {
            if (added != layer)
                return;
            display->setHeightSource(HeightSource::ReferencePlane); // after the window's
            connect(layer, &SWMM2DResultsLayer::topologyHandedOver, layer, [&, layer] {
                if (replaced)
                    return;
                replaced = true;
                planeAtHandOver = display->display().heightSource == HeightSource::ReferencePlane;
                layer->setTopologyHandOver(false);
                layer->holdSceneBuildAtHandOverForTests(gate.future());
                auto next = std::make_unique<HDF5Mesh2DSource>();
                if (next->open(fixture(QStringLiteral("mesh2d.2d.h5"))))
                    layer->setSource(std::move(next));        // before the old build's adoption
                QTest::qWait(500);                            // the old cells' geometry lands
                display->setSurfaceColor(QColor(10, 20, 30)); // a view pass
                QTest::qWait(200);
                // The layer holds no cells yet: any shown are the old source's.
                oldCellsShown = h.globe->mesh() && h.globe->mesh()->cellCount > 0;
                gate.finish();
            });
        });
    }));
    QVERIFY(replaced);
    QVERIFY2(planeAtHandOver, "the Ground was not the plane at the hand-over");
    QVERIFY2(!oldCellsShown, "the old source's cells were shown for the new one");
    QTRY_VERIFY2(h.globe->mesh() && h.globe->mesh()->cellCount == kCells,
                 "the view does not show the new source's cells");
    QTRY_VERIFY2(h.globe->meshLocator(), "no locator for the new cells");
    QCOMPARE(h.globe->meshLocator()->geomRevision, h.results->geomRevision());
}

void TestGlobeMeshView::aHandedOverGeometryWaitsForTheLayersFirstFrame()
{
    // D5-O1 (A/B 2026-12-23): the geometry started from the handed-over topology is shown with
    // the layer's first frame, not in the layer's adoption pass, where the cells' fields and
    // water would be built from no values on the GUI thread (0.25-1.3 s at 10M cells). The
    // layer's first frame is held, so its adoption comes first.
    Harness h;
    QVERIFY(h.open());
    QPromise<void> gate;
    gate.start();
    const auto release = qScopeGuard([&] {
        if (!gate.future().isFinished())
            gate.finish();
    });
    QVERIFY(h.addResults(true, true, [&](SWMM2DResultsLayer *layer) {
        // as the app: frames fitted off the GUI thread, a large mesh's fast surface
        layer->holdSurfaceFitsForTests(gate.future());
    }));
    // Adopted, its first frame asked for and held.
    QVERIFY(h.results->requestedTimeIndex() >= 0);
    QCOMPARE(h.results->currentTimeIndex(), -1);
    QVERIFY2(
        !QTest::qWaitFor([&] { return h.globe->mesh() && h.globe->mesh()->cellCount > 0; }, 1000),
        "the cells were shown before the layer's first frame");
    QCOMPARE(h.results->currentTimeIndex(), -1); // still held
    const quint64 builds = h.globe->meshGeometryBuilds();
    const quint64 reads = h.globe->meshTopologyBuilds();
    gate.finish();
    // (waitForMesh() would take the empty layer's 0-cell mesh.)
    QTRY_VERIFY2(h.globe->mesh() && h.globe->mesh()->cellCount == kCells,
                 "the view shows no cells once the layer shows its first frame");
    QTRY_VERIFY2(h.globe->meshLocator() &&
                     h.globe->meshLocator()->geomRevision == h.results->geomRevision(),
                 "no locator for the cells");
    QVERIFY(h.results->currentTimeIndex() >= 0);
    QVERIFY2(h.globe->meshGeometryFromHandOver(), "the handed-over geometry was not the one shown");
    QCOMPARE(h.globe->meshGeometryBuilds(), builds); // none started after the frame
    QCOMPARE(h.globe->meshTopologyBuilds(), reads);  // no topology read
}

void TestGlobeMeshView::aPlacementChangedMidBuildIsTheOneShown()
{
    // S5b: the placement changes twice while the bare geometry is built. The same cells keep
    // the geometry shown until a build lands; one build runs at a time; the build for the older
    // placement is not adopted; the geometry shown last is the latest placement's.
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    QTRY_VERIFY(h.globe->meshLocator());
    QVERIFY2(h.globe->mesh()->ownDepth, "the mesh is not bare at its bed");
    const auto first = h.globe->mesh();
    TerrainDisplayModel *display = h.window->terrainDisplay();
    const double exaggeration = display->display().exaggeration;
    PoolHold pool;
    QVERIFY2(pool.hold(), "the pool's threads were not all held");
    const quint64 builds = h.globe->meshGeometryBuilds();
    display->setExaggeration(exaggeration + 2.0);
    QTRY_VERIFY2(h.globe->meshGeometryBuilds() == builds + 1, "no geometry build started");
    QVERIFY2(h.globe->mesh() == first, "the same cells' geometry went while the next was built");
    display->setExaggeration(exaggeration + 5.0);
    QTest::qWait(50);
    QCOMPARE(h.globe->meshGeometryBuilds(), builds + 1); // the running one first
    QVERIFY(h.globe->mesh() == first);
    pool.release();
    QTRY_VERIFY2(h.globe->mesh() != first, "the latest placement's geometry never came");
    const auto shown = h.globe->mesh();
    QVERIFY(shown);
    const auto fresh = buildMeshSnapshot(meshTopology(*h.results), *h.globe->frame(),
                                         &h.globe->heightField(), MeshGroundGeometry::Locator);
    QVERIFY(fresh && !fresh->skirt.empty() && shown->skirt.size() == fresh->skirt.size());
    QVERIFY2(shown->meanHeight == fresh->meanHeight,
             qPrintable(QStringLiteral("the geometry shown is an older placement's: mean height "
                                       "%1 m, the latest's %2 m")
                            .arg(shown->meanHeight, 0, 'f', 4)
                            .arg(fresh->meanHeight, 0, 'f', 4)));
    QVERIFY(shown->skirt.front().anchor.z == fresh->skirt.front().anchor.z);
    QCOMPARE(h.globe->meshGeometryBuilds(), builds + 2);
}

void TestGlobeMeshView::aNewSourceMidBuildDropsTheOldCells()
{
    // S5b: while another layer's cells are built, the cells shown go with their locator (other
    // cells than the source's must never be drawn for it).
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addMeshLayer());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    QTRY_VERIFY(h.globe->meshLocator());
    QVERIFY2(h.globe->mesh()->ownDepth, "the results' mesh is not bare at its bed");
    PoolHold pool;
    QVERIFY2(pool.hold(), "the pool's threads were not all held");
    const quint64 builds = h.globe->meshGeometryBuilds();
    h.results->setVisible(false); // the mesh layer's cells now
    QTRY_VERIFY2(h.globe->meshGeometryBuilds() == builds + 1,
                 "no geometry build started for the mesh layer");
    QVERIFY2(!h.globe->mesh(), "the results' cells stayed while the mesh layer's were built");
    QVERIFY2(!h.globe->meshLocator(), "the results' locator stayed");
    pool.release();
    QVERIFY2(h.waitForMesh(), "the mesh layer's cells never came");
    QCOMPARE(h.globe->mesh()->geomRevision, h.meshLayer->geomRevision());
    QCOMPARE(h.globe->mesh()->cellCount, kCells);
    // S5 (2026-12-12): its locator was started beside its geometry.
    QTRY_VERIFY2(h.globe->meshLocator(), "no locator for the mesh layer");
    QVERIFY2(h.globe->meshLocatorCameWithGeometry(),
             "the mesh layer's locator was built after its geometry");
    QCOMPARE(h.globe->meshLocator()->geomRevision, h.meshLayer->geomRevision());
}

void TestGlobeMeshView::aCanvasCrsChangeMidBuildDropsTheOldFrame()
{
    // S5b: a results layer without a CRS of its own keeps its coordinates (and its geometry
    // revision) on another canvas CRS; the geometry built in the old frame must not stay on
    // screen while the new frame's is built, nor be adopted (MeshPlacementKey::frameRevision).
    Harness h;
    QVERIFY(h.open());
    auto source = std::make_unique<HDF5Mesh2DSource>();
    QVERIFY(source->open(fixture(QStringLiteral("mesh2d.2d.h5"))));
    h.results = new SWMM2DResultsLayer(QStringLiteral("2D Results"), nullptr);
    h.results->setFallbackCoordinateScale(1.0);
    h.results->setSource(std::move(source));
    h.canvas->addLayer(h.results, false); // no CRS: its coordinates are the canvas's
    QTRY_COMPARE(h.results->cellCount(), kCells);
    QVERIFY(h.waitForMesh());
    QTRY_VERIFY(h.globe->meshLocator());
    QVERIFY2(h.globe->mesh()->ownDepth, "the mesh is not bare at its bed");
    const auto first = h.globe->mesh();
    const quint64 revision = h.results->geomRevision();
    PoolHold pool;
    QVERIFY2(pool.hold(), "the pool's threads were not all held");
    const quint64 builds = h.globe->meshGeometryBuilds();
    QVERIFY(h.canvas->setCanvasSRSByCode(QStringLiteral("EPSG"), 32633));
    QTRY_VERIFY2(h.globe->meshGeometryBuilds() == builds + 1, "no geometry build started");
    QCOMPARE(h.results->geomRevision(), revision); // the same cells, another frame
    QVERIFY2(!h.globe->mesh(), "the old frame's geometry stayed while the new one was built");
    pool.release();
    QVERIFY2(h.waitForMesh(), "the new frame's geometry never came");
    const auto shown = h.globe->mesh();
    QVERIFY(shown != first);
    const auto fresh = buildMeshSnapshot(meshTopology(*h.results), *h.globe->frame(),
                                         &h.globe->heightField(), MeshGroundGeometry::Locator);
    QVERIFY(fresh && !fresh->skirt.empty() && shown->skirt.size() == fresh->skirt.size());
    const Vec3d a = shown->skirt.front().anchor;
    const Vec3d b = fresh->skirt.front().anchor;
    QVERIFY2(a.x == b.x && a.y == b.y && a.z == b.z, "the geometry shown is not the new frame's");
    // S5 (2026-12-12): the new frame's locator was started beside its geometry (the old frame's
    // was not kept for it).
    QTRY_VERIFY2(h.globe->meshLocator(), "no locator in the new frame");
    QVERIFY2(h.globe->meshLocatorCameWithGeometry(),
             "the new frame's locator was built after its geometry");
}

void TestGlobeMeshView::aGeometryChangeWaitsForTheViewsRead()
{
    // S5b: the view reads a results layer's topology on a worker under the layer's hold: a
    // change of the layer's geometry (here closing its source) waits for that read.
    constexpr int kHeldMs = 300;
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    QTRY_VERIFY(h.globe->meshLocator());
    TerrainDisplayModel *display = h.window->terrainDisplay();
    PoolHold pool;
    QVERIFY2(pool.hold(), "the pool's threads were not all held");
    const quint64 builds = h.globe->meshGeometryBuilds();
    display->setExaggeration(display->display().exaggeration + 2.0);
    QTRY_VERIFY2(h.globe->meshGeometryBuilds() == builds + 1, "no geometry build started");
    std::thread releaser([&pool] {
        QThread::msleep(kHeldMs);
        pool.release();
    });
    QElapsedTimer clock;
    clock.start();
    h.results->closeSource();
    const qint64 waited = clock.elapsed();
    releaser.join();
    QVERIFY2(waited >= kHeldMs - 50,
             qPrintable(QStringLiteral("closeSource returned after %1 ms, before the view's read "
                                       "(held %2 ms) could run")
                            .arg(waited)
                            .arg(kHeldMs)));
}

void TestGlobeMeshView::theLocatorComesWithItsGeometry()
{
    // Scalability S5 (2026-12-12): a bare geometry's locator had a job of its own, started only
    // once the geometry landed: at 10M cells the cells waited 3-6 s more for it (a bare geometry
    // draws nothing without its locator). Both need only the topology and the relief: the
    // geometry's job starts the locator beside the geometry (which does not wait for it).
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    QTRY_VERIFY(h.globe->meshLocator());
    QVERIFY2(h.globe->mesh()->ownDepth, "the mesh is not bare at its bed");
    QVERIFY2(h.globe->meshLocatorCameWithGeometry(),
             "the first display's locator was built after its geometry");
    QCOMPARE(h.globe->meshLocatorBuilds(), h.globe->meshGeometryBuilds());
    const auto first = h.globe->mesh();
    const auto firstLocator = h.globe->meshLocator();
    TerrainDisplayModel *display = h.window->terrainDisplay();
    const quint64 builds = h.globe->meshGeometryBuilds();
    const quint64 locatorBuilds = h.globe->meshLocatorBuilds();
    {
        // A new relief, the pool held (the job waits queued): the locator's build starts with
        // the geometry's, and the same cells keep both until they land.
        PoolHold pool;
        QVERIFY2(pool.hold(), "the pool's threads were not all held");
        display->setExaggeration(display->display().exaggeration + 2.0);
        QTRY_VERIFY2(h.globe->meshGeometryBuilds() == builds + 1, "no geometry build started");
        QVERIFY2(h.globe->meshLocatorBuilds() == locatorBuilds + 1,
                 "the locator's build waits for its geometry to land");
        QVERIFY(h.globe->mesh() == first && h.globe->meshLocator() == firstLocator);
    }
    // Both were done before the view heard of either (the hold waits for its pool): the pass
    // that adopts the new geometry adopts its locator (a bare geometry draws nothing without
    // one). One event-loop pass at a time.
    QDeadlineTimer deadline(10000);
    while (!deadline.hasExpired() && h.globe->mesh() == first) {
        QCoreApplication::processEvents();
        if (h.globe->mesh() == first)
            QTest::qSleep(1);
    }
    QVERIFY2(h.globe->mesh() != first, "the new relief's geometry never came");
    QVERIFY2(h.globe->meshLocator() && h.globe->meshLocator() != firstLocator,
             "the geometry came without its locator, done before it landed");
    QVERIFY(h.globe->meshLocatorCameWithGeometry());
    QVERIFY(h.globe->meshLocatorBuiltOffGuiThread());
    QVERIFY(!h.globe->meshLocatorPending());
    QVERIFY(h.globe->sceneItem()->mesh() == h.globe->mesh());
    QTRY_VERIFY2(h.globe->sceneItem()->meshLocator() == h.globe->meshLocator(),
                 "the item does not hold the locator");
    // Built for the new relief: a fresh build's tables (the old relief's differ).
    const auto fresh =
        buildMeshLocator(meshTopology(*h.results), *h.globe->frame(), &h.globe->heightField());
    QVERIFY(fresh && !fresh->leaves.empty());
    const auto shown = h.globe->meshLocator();
    QVERIFY(firstLocator->leaves.front().midHeight != fresh->leaves.front().midHeight);
    QCOMPARE(shown->leaves.size(), fresh->leaves.size());
    for (std::size_t l = 0; l < fresh->leaves.size(); ++l)
        QVERIFY2(shown->leaves[l].midHeight == fresh->leaves[l].midHeight,
                 qPrintable(QStringLiteral("leaf %1 stands at %2 m, the new relief's at %3 m")
                                .arg(l)
                                .arg(shown->leaves[l].midHeight, 0, 'f', 4)
                                .arg(fresh->leaves[l].midHeight, 0, 'f', 4)));
    QVERIFY(shown->leafTables == fresh->leafTables);
    QTest::qWait(100);
    QCOMPARE(h.globe->meshLocatorBuilds(), locatorBuilds + 1); // none after it
    QCOMPARE(h.globe->meshGeometryBuilds(), builds + 1);

    // A geometry with triangles (the mesh on the mesh-bed Ground) is built on the GUI thread; a
    // new relief's locator still has a job of its own after it.
    display->setMeshPlacement(MeshPlacement::Draped);
    QTRY_VERIFY2(h.globe->mesh() && h.globe->mesh()->onGround && !h.globe->mesh()->chunks.empty(),
                 "the mesh is not on the mesh-bed Ground with its triangles");
    QTRY_VERIFY(h.globe->meshLocator() && !h.globe->meshLocatorPending());
    const auto onTheBed = h.globe->meshLocator();
    display->setExaggeration(display->display().exaggeration + 1.0);
    QTRY_VERIFY2(h.globe->meshLocator() && h.globe->meshLocator() != onTheBed,
                 "no locator for the new relief on the mesh-bed Ground");
    QVERIFY2(!h.globe->meshLocatorCameWithGeometry(),
             "a triangles geometry's locator says it came with its geometry");
    QVERIFY(h.globe->meshLocatorBuiltOffGuiThread());
}

void TestGlobeMeshView::aLocatorStillBuildingIsTheOnePending()
{
    // S5 (2026-12-12): the geometry does not wait for the locator started beside it (the view's
    // adoption pass, seconds at 10M cells, runs while the locator builds). Still building when
    // the geometry is adopted, that build is the locator job pending: adopted when it lands, no
    // other started. Every pool thread held; one let go runs the geometry's job, which queues
    // the locator behind a second hold, so the geometry lands first.
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    QTRY_VERIFY(h.globe->meshLocator() && !h.globe->meshLocatorPending());
    QVERIFY2(h.globe->mesh()->ownDepth, "the mesh is not bare at its bed");
    const auto first = h.globe->mesh();
    const auto firstLocator = h.globe->meshLocator();
    TerrainDisplayModel *display = h.window->terrainDisplay();
    const quint64 builds = h.globe->meshGeometryBuilds();
    const quint64 locatorBuilds = h.globe->meshLocatorBuilds();

    QThreadPool *pool = QThreadPool::globalInstance();
    const int threads = pool->maxThreadCount();
    QSemaphore gate;
    QSemaphore gate2;
    std::atomic<int> held{0};
    std::atomic<bool> held2{false};
    const auto cleanup = qScopeGuard([&] { // every hold let go and done before the gates go
        gate.release(threads);
        gate2.release();
        pool->waitForDone(10000);
    });
    for (int i = 0; i < threads; ++i)
        pool->start([&] {
            held.fetch_add(1);
            gate.acquire();
        });
    QVERIFY2(QTest::qWaitFor([&] { return held.load() == threads; }, 10000),
             "the pool's threads were not all held");
    display->setExaggeration(display->display().exaggeration + 2.0);
    QTRY_VERIFY2(h.globe->meshGeometryBuilds() == builds + 1, "no geometry build started");
    QCOMPARE(h.globe->meshLocatorBuilds(), locatorBuilds + 1);
    pool->start([&] {
        held2 = true;
        gate2.acquire();
    });
    gate.release(1); // one thread: the geometry's job, then the second hold
    QTRY_VERIFY2(h.globe->mesh() != first, "the new relief's geometry never came");
    QTRY_VERIFY2(held2.load(), "the second hold never ran");
    QVERIFY2(h.globe->meshLocatorPending(), "the locator still building is not the job pending");
    QVERIFY2(!h.globe->meshLocator(), "the old relief's locator stayed with the new geometry");
    QCOMPARE(h.globe->meshLocatorBuilds(), locatorBuilds + 1); // none started for it
    gate.release(threads - 1);
    gate2.release();
    QTRY_VERIFY2(h.globe->meshLocator() && h.globe->meshLocator() != firstLocator,
                 "the locator never landed");
    QVERIFY(!h.globe->meshLocatorPending());
    QVERIFY2(h.globe->meshLocatorCameWithGeometry(),
             "the locator adopted is not the one started beside the geometry");
    QVERIFY(h.globe->meshLocatorBuiltOffGuiThread());
    QCOMPARE(h.globe->meshLocatorBuilds(), locatorBuilds + 1);
    QCOMPARE(h.globe->meshGeometryBuilds(), builds + 1);
    const auto fresh =
        buildMeshLocator(meshTopology(*h.results), *h.globe->frame(), &h.globe->heightField());
    QVERIFY(fresh && fresh->leafTables == h.globe->meshLocator()->leafTables);
    QTRY_VERIFY2(h.globe->sceneItem()->meshLocator() == h.globe->meshLocator(),
                 "the item does not hold the locator");

    // A locator job of the view's own after it (the mesh on the mesh-bed Ground: triangles,
    // built on the GUI thread, then a new relief) says so.
    display->setMeshPlacement(MeshPlacement::Draped);
    QTRY_VERIFY2(h.globe->mesh() && h.globe->mesh()->onGround && !h.globe->mesh()->chunks.empty(),
                 "the mesh is not on the mesh-bed Ground with its triangles");
    QTRY_VERIFY(h.globe->meshLocator() && !h.globe->meshLocatorPending());
    const auto onTheBed = h.globe->meshLocator();
    display->setExaggeration(display->display().exaggeration + 1.0);
    QTRY_VERIFY2(h.globe->meshLocator() && h.globe->meshLocator() != onTheBed,
                 "no locator for the new relief on the mesh-bed Ground");
    QVERIFY2(!h.globe->meshLocatorCameWithGeometry(),
             "the view's own locator job says it was a geometry's");
}

void TestGlobeMeshView::aClosedViewWaitsForTheLocatorBesideItsGeometry_data()
{
    QTest::addColumn<bool>("dropped");
    QTest::newRow("geometry-unheard") << false;
    QTest::newRow("geometry-dropped") << true; // heard, its layer hidden: not adopted
}

void TestGlobeMeshView::aClosedViewWaitsForTheLocatorBesideItsGeometry()
{
    // Owner 2026-12-12 (a Bellinge window closed after a live run crashed on a pool thread): the
    // locator started beside a geometry reads the relief, and with a terrain that is the view's
    // own terrain source. A view closed after the geometry landed waited for the geometry alone
    // (before it heard so) or for nothing (heard, and dropped with its hidden layer): the locator
    // ran on after the view was gone. Every pool thread held; one let go runs the geometry's job,
    // which queues the locator behind a second hold; the window closes, and another thread lets
    // the holds go a moment later.
    QFETCH(bool, dropped);
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    QTRY_VERIFY(h.globe->meshLocator() && !h.globe->meshLocatorPending());
    QVERIFY2(h.globe->mesh()->ownDepth, "the mesh is not bare at its bed");
    TerrainDisplayModel *display = h.window->terrainDisplay();
    const quint64 builds = h.globe->meshGeometryBuilds();
    const quint64 locatorBuilds = h.globe->meshLocatorBuilds();

    QThreadPool *pool = QThreadPool::globalInstance();
    const int threads = pool->maxThreadCount();
    QSemaphore gate;
    QSemaphore gate2;
    std::atomic<int> held{0};
    std::atomic<bool> held2{false};
    std::atomic<bool> released{false};
    std::thread releaser;
    const auto cleanup = qScopeGuard([&] { // every hold let go and done before the gates go
        if (releaser.joinable())
            releaser.join();
        gate.release(threads);
        gate2.release();
        pool->waitForDone(10000);
    });
    for (int i = 0; i < threads; ++i)
        pool->start([&] {
            held.fetch_add(1);
            gate.acquire();
        });
    QVERIFY2(QTest::qWaitFor([&] { return held.load() == threads; }, 10000),
             "the pool's threads were not all held");
    display->setExaggeration(display->display().exaggeration + 2.0);
    QTRY_VERIFY2(h.globe->meshGeometryBuilds() == builds + 1, "no geometry build started");
    QCOMPARE(h.globe->meshLocatorBuilds(), locatorBuilds + 1); // in the geometry's job
    pool->start([&] {
        held2 = true;
        gate2.acquire();
    });
    gate.release(1); // one thread: the geometry's job, then the second hold
    // No event processed: the view does not hear the geometry landed.
    for (int i = 0; i < 10000 && !held2.load(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    QVERIFY2(held2.load(), "the second hold never ran");
    if (dropped) {
        h.results->setVisible(false);
        QTRY_VERIFY2(!h.globe->mesh(), "the hidden layer's mesh stayed");
        QTest::qWait(300); // the geometry heard, and dropped
    }
    releaser = std::thread([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        released = true;
        gate.release(threads - 1);
        gate2.release();
    });
    delete h.window;
    h.window = nullptr;
    QVERIFY2(released.load(), "the view closed before the locator it started had run");
}

void TestGlobeMeshView::aNewReliefWaitsForTheLocatorStillBuilding()
{
    // Owner 2026-12-13: a locator job of the view's own reads the relief (under a terrain, the
    // view's terrain source). A new relief while one built replaced it on the watcher, and a view
    // closed then waited for the newer job alone. One job at a time, as the geometry's and the
    // bands': the build for the new relief starts when the one building lands. The mesh on the
    // mesh-bed Ground (triangles, built on the GUI thread): each relief's locator is a job of the
    // view's own; the pool held, the first waits queued.
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    TerrainDisplayModel *display = h.window->terrainDisplay();
    display->setMeshPlacement(MeshPlacement::Draped);
    QTRY_VERIFY2(h.globe->mesh() && h.globe->mesh()->onGround && !h.globe->mesh()->chunks.empty(),
                 "the mesh is not on the mesh-bed Ground with its triangles");
    QTRY_VERIFY(h.globe->meshLocator() && !h.globe->meshLocatorPending());
    const auto onTheBed = h.globe->meshLocator();
    const quint64 builds = h.globe->meshLocatorBuilds();
    {
        PoolHold pool;
        QVERIFY2(pool.hold(), "the pool's threads were not all held");
        display->setExaggeration(display->display().exaggeration + 1.0);
        QTRY_VERIFY2(h.globe->meshLocatorBuilds() == builds + 1, "no build started");
        QVERIFY(h.globe->meshLocatorPending());
        const auto firstRelief = h.globe->mesh();
        display->setExaggeration(display->display().exaggeration + 1.0);
        QTRY_VERIFY2(h.globe->mesh() != firstRelief, "the second relief's geometry never came");
        QTest::qWait(100);
        QVERIFY2(h.globe->meshLocatorBuilds() == builds + 1,
                 "a second locator job started while the first built");
        QVERIFY(h.globe->meshLocatorPending());
    }
    // The first lands stale (the relief moved on): the build for the second starts then.
    QTRY_VERIFY2(h.globe->meshLocator() && h.globe->meshLocator() != onTheBed &&
                     !h.globe->meshLocatorPending(),
                 "no locator for the second relief");
    QCOMPARE(h.globe->meshLocatorBuilds(), builds + 2);
    QVERIFY(!h.globe->meshLocatorCameWithGeometry());
    const auto fresh =
        buildMeshLocator(meshTopology(*h.results), *h.globe->frame(), &h.globe->heightField());
    QVERIFY(fresh && !fresh->leaves.empty());
    const auto shown = h.globe->meshLocator();
    QCOMPARE(shown->leaves.size(), fresh->leaves.size());
    for (std::size_t l = 0; l < fresh->leaves.size(); ++l)
        QVERIFY2(shown->leaves[l].midHeight == fresh->leaves[l].midHeight,
                 qPrintable(QStringLiteral("leaf %1 stands at %2 m, the second relief's at %3 m")
                                .arg(l)
                                .arg(shown->leaves[l].midHeight, 0, 'f', 4)
                                .arg(fresh->leaves[l].midHeight, 0, 'f', 4)));
    QVERIFY(shown->leafTables == fresh->leafTables);
    QTRY_VERIFY2(h.globe->sceneItem()->meshLocator() == shown,
                 "the item does not hold the locator");
}

void TestGlobeMeshView::theMeshAppearsInTheScene()
{
    Harness h;
    QVERIFY(h.open());
    QVERIFY(!h.globe->mesh());
    QVERIFY(h.addResults());
    QVERIFY2(h.waitForMesh(), "the view built no mesh for the 2D results layer");
    const auto mesh = h.globe->mesh();
    QCOMPARE(mesh->cellCount, kCells);
    // S4 (2026-12-12): at its bed (the mesh-bed Ground's placement) the geometry is bare: no
    // triangle is placed on the GUI thread, the locator draws the cells and their depth.
    QVERIFY2(!mesh->onGround && mesh->ownDepth, "the mesh is not bare at its bed");
    QCOMPARE(mesh->vertexCount(), std::size_t(0));
    QCOMPARE(mesh->geomRevision, h.results->geomRevision());
    QVERIFY2(!mesh->skirt.empty(), "no skirt");
    QCOMPARE(mesh->boundaryLoopsCanvas.size(), std::size_t(1));
    QTRY_VERIFY2(h.globe->meshLocator(), "no locator for the mesh at its bed");
    const auto colors = h.globe->meshColors();
    QCOMPARE(colors->cellCount, kCells);
    QCOMPARE(colors->time, h.results->currentTimeIndex());
    // Phase D (D2): a cell shows its own color or a display drawn per pixel over it.
    const std::vector<bool> shown = h.drawnCells();
    const int wet = int(std::count(shown.begin(), shown.end(), true));
    QVERIFY2(wet > 0, "no cell is drawn at the current time");

    // Owner 2026-12-08 (the mesh representation would not turn off): alone, the results color
    // their wet cells only, as in 2D (the results layer's own mesh row is in no tree).
    QVERIFY(h.showTime(kWetTime));
    const std::vector<bool> shownAlone = h.drawnCells();
    const int dry = int(std::count(shownAlone.begin(), shownAlone.end(), false));
    QVERIFY2(dry > 0, "every cell is drawn at a time when 30 % of them are dry");
    QTest::qWait(100); // the imagery sync runs on a zero timer
    QVERIFY2(!hasMask(*h.globe), "a terrain mask under the mesh");
    // The mesh layer's fill under them colors every cell (R2); no mask either way.
    QVERIFY(h.addMeshLayer());
    const auto everyCell = [&] {
        const std::vector<bool> shown = h.drawnCells();
        return !shown.empty() && std::all_of(shown.begin(), shown.end(), [](bool s) { return s; });
    };
    QVERIFY2(QTest::qWaitFor(everyCell, 5000), "the mesh layer's fill colors not every cell");
    QVERIFY2(!hasMask(*h.globe), "a terrain mask under the mesh layer's fill");
    // Its cell row hidden, the dry cells show nothing again; shown, every cell again.
    h.meshLayer->meshFillSublayer()->setVisible(false);
    QVERIFY2(QTest::qWaitFor([&] { return !everyCell(); }, 5000),
             "the dry cells stayed colored with the mesh layer's cells hidden");
    QVERIFY2(!hasMask(*h.globe), "a terrain mask with the mesh layer's cells hidden");
    h.meshLayer->meshFillSublayer()->setVisible(true);
    QVERIFY2(QTest::qWaitFor(everyCell, 5000),
             "the dry cells did not come back with the mesh layer's cells");
}

void TestGlobeMeshView::aStepRecolors()
{
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    const auto mesh = h.globe->mesh();
    const auto before = h.globe->meshColors();
    const auto beforeFields = h.globe->meshFields();
    const int from = h.results->currentTimeIndex();
    const int to = from == 0 ? 1 : 0;
    h.results->setCurrentTimeIndex(to);
    QVERIFY2(QTest::qWaitFor([&] { return h.globe->meshColors() != before; }, 5000),
             "the step changed no colors");
    const auto after = h.globe->meshColors();
    QCOMPARE(after->time, to);
    QVERIFY2(h.globe->mesh() == mesh, "the step rebuilt the mesh");
    // Phase D (D2): the cells' colors or the displays drawn per pixel over them.
    const auto afterFields = h.globe->meshFields();
    QVERIFY2(after->colors != before->colors || (beforeFields ? hashOf(*beforeFields) : 0u) !=
                                                    (afterFields ? hashOf(*afterFields) : 0u),
             "the colors and the fields are the same as before the step");
}

void TestGlobeMeshView::hidingTheLayerRemovesIt()
{
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    h.results->setVisible(false);
    QVERIFY2(QTest::qWaitFor([&] { return !h.globe->mesh(); }, 5000), "the mesh stayed");
    QVERIFY(!h.globe->meshColors());
    h.results->setVisible(true);
    QVERIFY2(h.waitForMesh(), "the mesh did not come back");
}

void TestGlobeMeshView::theSelectToolLeavesTheMesh()
{
    // Owner 2026-12-08 ("Mesh selection has its own selection tools and should not be selectable
    // with the general purpose selection tool"): the Select tool's clicks on cells, plain, Shift
    // or Control, select no cell and leave the mesh selection the mesh tools made (a MeshCell ref
    // on the project's selection bus, shown by the active 2D results layer and the view's flags);
    // a click on bare ground leaves it too. The tool still selects the pipe drawn over the mesh.
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    QVERIFY(h.showTime(kWetTime));
    h.window->setActive2DResultsLayer(h.results); // As the app does when it adds the layer.
    SelectionManager *bus = h.window->selectionManager();
    SWMMModelLayer *model = h.window->modelLayer();
    QVERIFY(bus && model);

    // C1 crosses the mesh at y = 6100020: cells within 8 m of it are left out, so the tool's
    // tolerance search cannot take a click on a cell for the pipe.
    const double pipeY = 6100020.0;
    const auto awayFromThePipe = [&](int from) {
        for (int c = h.wetCellFrom(from); c >= 0; c = h.wetCellFrom(c + 1))
            if (std::abs(h.centerOf(c).y() - pipeY) > 8.0)
                return c;
        return -1;
    };
    const int a = awayFromThePipe(0);
    QVERIFY(a >= 0);
    const int b = awayFromThePipe(a + 1);
    QVERIFY(b >= 0);

    // The mesh tools' selection: cell a.
    const SWMMObjectRef refA = mesh::MeshObjectRef::cell(QString(), a);
    bus->select(refA, SelectionManager::Replace);
    QTRY_COMPARE(h.results->highlightedCells(), (QSet<int>{a}));
    QTRY_VERIFY(h.globe->meshSelection() && h.globe->meshSelection()->selectedCount == 1);

    h.lookDownAt(h.centerOf(b), h.shown(h.bedOf(b)), 60.0);
    h.window->activateSelectTool();
    const std::optional<QPoint> pb = h.pixelOfCell(b);
    QVERIFY(pb);
    const QSet<SWMMObjectRef> before = bus->selection();
    for (const Qt::KeyboardModifiers modifiers :
         {Qt::KeyboardModifiers(Qt::NoModifier), Qt::KeyboardModifiers(Qt::ShiftModifier),
          Qt::KeyboardModifiers(Qt::ControlModifier)}) {
        h.clickAt(*pb, modifiers);
        QCoreApplication::processEvents();
        QVERIFY2(!bus->contains(mesh::MeshObjectRef::cell(QString(), b)),
                 qPrintable(QStringLiteral("the Select tool selected cell %1 (modifiers %2)")
                                .arg(b)
                                .arg(int(modifiers))));
        QVERIFY2(bus->selection() == before,
                 qPrintable(QStringLiteral("the Select tool's click on a cell changed the "
                                           "selection (modifiers %1)")
                                .arg(int(modifiers))));
        QCOMPARE(h.results->highlightedCells(), (QSet<int>{a}));
        QVERIFY(model->selectedElementNames().isEmpty());
    }
    QVERIFY(h.globe->meshSelection() && h.globe->meshSelection()->selectedCount == 1);
    QCOMPARE(h.globe->meshSelection()->flags[std::size_t(a)], quint8(1));

    // A click on the ground outside the mesh leaves the mesh selection.
    double west = std::numeric_limits<double>::max();
    for (const QPointF &p : h.results->m_sceneVerts)
        west = std::min(west, p.x());
    h.lookDownAt(QPointF(west - 400.0, h.centerOf(a).y()), 0.0, 300.0);
    h.clickAt(h.canvas->rect().center());
    QCoreApplication::processEvents();
    QVERIFY2(bus->contains(refA), "the Select tool's click on bare ground cleared the mesh cells");
    QCOMPARE(h.results->highlightedCells(), (QSet<int>{a}));

    // The pipe drawn over the mesh is still the Select tool's.
    h.lookDownAt(QPointF(500020.0, pipeY), 0.0, 60.0);
    h.clickAt(h.canvas->rect().center());
    QTRY_COMPARE(model->selectedElementNames(), QStringList{QStringLiteral("C1")});
}

namespace
{

/*!
 * \brief S2 (Slice C): event-loop passes one at a time (what a pass posts waits for the next)
 *        until \p done holds or \p ms pass; true when it held. What the last pass left is then
 *        seen before anything it started (a worker's result) can land.
 */
template <typename Done> bool passesUntil(const Done &done, int ms)
{
    QDeadlineTimer deadline(ms);
    while (!deadline.hasExpired()) {
        QCoreApplication::processEvents();
        if (done())
            return true;
        QTest::qSleep(1);
    }
    return done();
}

/*!
 * \brief S2 (B3): the view's mesh is on the ground without triangles (the locator draws it) and
 *        its locator's band under every leaf holds \p ground: the mesh stands on that terrain.
 */
bool bandsHold(const GlobeView &globe, double ground)
{
    const auto mesh = globe.mesh();
    const auto locator = globe.meshLocator();
    const auto bands = globe.meshLocatorBands();
    if (!mesh || !mesh->onGround || !mesh->chunks.empty() || !locator || !bands ||
        bands->minMax.size() != locator->leaves.size() * 2 || locator->leaves.empty())
        return false;
    for (std::size_t l = 0; l < locator->leaves.size(); ++l) {
        const double lo = locator->leaves[l].midHeight + bands->minMax[2 * l];
        const double hi = locator->leaves[l].midHeight + bands->minMax[2 * l + 1];
        if (!(lo <= ground && ground <= hi))
            return false;
    }
    return true;
}

} // namespace

void TestGlobeMeshView::aBuriedPipeUnderTheMeshIsPicked()
{
    // Owner 2026-12-09 ("The link selection appears to be an issue for items below the terrain.
    // I want to be able to select them."): the network at its inverts under a flat 20 m terrain,
    // the mesh draped on it over the buried pipe C1, whose ghost the network draws over the mesh.
    // The pick named the cell (a feature the terrain hid lost to the mesh), so the Select tool
    // fell back to the map search around the pipe, where the node J1 within the click tolerance
    // won. Seen from the east 60 degrees off straight down, C1 3 m inside the mesh's west edge
    // (13 m from J1) is the pick's and the Select tool's; the cell beside it is still the pick's.
    constexpr double kGround = 20.0;
    constexpr double kPipeX = 500003.0;
    constexpr double kPipeY = 6100020.0;
    // C1 runs from J1 (invert 9, x 499990) to O1 (invert 8, x 500050); its axis is 0.5 m up.
    const double axis = 9.0 - (kPipeX - 499990.0) / 60.0 + 0.5;
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    QVERIFY(h.showTime(kWetTime));
    const GeoFrame &frame = *h.globe->frame();
    SceneCameraModel *camera = h.globe->camera();

    // A flat Float32 GeoTIFF in WGS84, half a degree each way around the mesh.
    double lon = 0.0;
    double lat = 0.0;
    QVERIFY(frame.canvasToGeodetic(kPipeX, kPipeY, lon, lat));
    const double west = std::floor(lon) - 0.5;
    const double north = std::ceil(lat) + 0.5;
    const QString path =
        QStringLiteral(SWMMVIS_GLOBE_TEST_OUTPUT) + QStringLiteral("/buried-pipe-flat-20m.tif");
    {
        GDALAllRegister();
        GDALDriver *driver = GetGDALDriverManager()->GetDriverByName("GTiff");
        QVERIFY(driver);
        constexpr int kPixels = 400; // 0.005 degrees each
        GDALDataset *ds =
            driver->Create(path.toUtf8().constData(), kPixels, kPixels, 1, GDT_Float32, nullptr);
        QVERIFY(ds);
        double transform[6] = {west, 2.0 / kPixels, 0.0, north, 0.0, -2.0 / kPixels};
        ds->SetGeoTransform(transform);
        OGRSpatialReference wgs84;
        wgs84.importFromEPSG(4326);
        char *wkt = nullptr;
        wgs84.exportToWkt(&wkt);
        ds->SetProjection(wkt);
        CPLFree(wkt);
        std::vector<float> heights(std::size_t(kPixels) * kPixels, float(kGround));
        const CPLErr written = ds->GetRasterBand(1)->RasterIO(
            GF_Write, 0, 0, kPixels, kPixels, heights.data(), kPixels, kPixels, GDT_Float32, 0, 0);
        GDALClose(ds);
        QCOMPARE(written, CE_None);
    }
    TerrainSource source;
    source.path = path;
    source.name = QStringLiteral("flat");
    h.window->terrainDisplay()->setSource(source);
    TerrainTileSource *terrain = h.globe->terrain();
    QVERIFY(terrain);
    QVERIFY2(QTest::qWaitFor([&] { return terrain->probe().ok; }, 10000), "no probe");

    Vec3d target;
    QVERIFY(frame.canvasToWorld(kPipeX, kPipeY, kGround, target));
    camera->setMode(SceneCameraModel::Mode::Perspective);
    camera->lookAt(target, 120.0, 270.0, 60.0);
    // The tiles under the mesh, the nodes and the eye, as the renderer's frames would ask.
    const int zoom = terrain->maxDataZoom();
    QVERIFY(zoom >= 0);
    QSet<TileId> tiles;
    for (const QPointF &p :
         {QPointF(499990.0, kPipeY), QPointF(500050.0, kPipeY), QPointF(500000.0, 6100000.0),
          QPointF(500040.0, 6100040.0), QPointF(500200.0, kPipeY)}) {
        QVERIFY(frame.canvasToGeodetic(p.x(), p.y(), lon, lat));
        tiles.insert(TilePyramid::tileAt(lon, lat, zoom));
    }
    const QPointF center(0.5 * camera->view().viewport.width(),
                         0.5 * camera->view().viewport.height());
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     for (const TileId &tile : tiles)
                         (void)terrain->heightTile(tile, true);
                     terrain->endFrame();
                     double x = 0.0;
                     double y = 0.0;
                     double height = 0.0;
                     const std::optional<Vec3d> hit = camera->worldAt(center);
                     return hit && frame.worldToCanvas(*hit, x, y, height) &&
                            std::abs(height - kGround) < 0.5;
                 },
                 20000),
             "the terrain never reached the 3D view");
    // The mesh on the terrain (S2 B3: without triangles, its locator's bands holding the
    // terrain), the network at its inverts.
    QVERIFY2(QTest::qWaitFor([&] { return bandsHold(*h.globe, kGround); }, 5000),
             "the mesh never stood on the terrain by its locator's bands (or it still carries "
             "triangles)");
    // The fixture's two nodes share a row, so the model's extent is a line (MapExtent rejects it)
    // and no stored tile re-places the network: it is placed at its inverts once the tiles are in.
    // Its nodes' rings then lie on the terrain.
    h.window->terrainDisplay()->setNetworkPlacement(NetworkPlacement::AtInverts);
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     const auto network = h.globe->network();
                     if (!network || !network->elevated || network->onTop)
                         return false;
                     int rings = 0;
                     for (const NetworkChunk &chunk : network->chunks)
                         for (const NetworkMarker &marker : chunk.markers) {
                             const Vec3d at =
                                 chunk.anchor +
                                 Vec3d(marker.position[0], marker.position[1], marker.position[2]);
                             if (std::abs(GeoFrame::geodeticFromEcef(at).height - kGround) > 0.05)
                                 return false;
                             ++rings;
                         }
                     return rings == 2;
                 },
                 5000),
             "the nodes' rings never lay on the terrain");

    const std::optional<QPoint> pipe = h.pixelOf(QPointF(kPipeX, kPipeY), axis);
    QVERIFY(pipe && h.canvas->rect().contains(*pipe));
    // Under that pixel the ray meets the terrain (the mesh on it) first, inside the mesh: the pipe
    // is buried there.
    {
        const std::optional<Vec3d> hit =
            camera->worldAt(QPointF(h.globe->mapFrom(h.canvas, *pipe)));
        QVERIFY(hit);
        double x = 0.0;
        double y = 0.0;
        double height = 0.0;
        QVERIFY(frame.worldToCanvas(*hit, x, y, height));
        QVERIFY2(std::abs(height - kGround) < 0.5 && x > 500002.0 && x < 500038.0 &&
                     y > 6100002.0 && y < 6100038.0,
                 qPrintable(QStringLiteral("the ray meets the surface at (%1, %2, %3)")
                                .arg(x, 0, 'f', 2)
                                .arg(y, 0, 'f', 2)
                                .arg(height, 0, 'f', 2)));
    }
    const auto describe = [](const std::optional<MapSurfacePick> &pick) {
        return pick ? pick->elementType + QLatin1Char(' ') + pick->name : QStringLiteral("nothing");
    };
    // Beside the pipe, the cell.
    const std::optional<MapSurfacePick> beside = h.pickAt(*pipe + QPoint(25, 0));
    QVERIFY2(beside && beside->elementType == QLatin1String("Cell"), qPrintable(describe(beside)));
    // On the pipe, the pipe.
    const std::optional<MapSurfacePick> onPipe = h.pickAt(*pipe);
    QVERIFY2(onPipe && onPipe->elementType == QLatin1String("Link") &&
                 onPipe->name == QLatin1String("C1"),
             qPrintable(describe(onPipe)));

    SWMMModelLayer *model = h.window->modelLayer();
    QVERIFY(model);
    model->clearSelection();
    h.window->activateSelectTool();
    h.clickAt(*pipe);
    QTRY_COMPARE(model->selectedElementNames(), QStringList{QStringLiteral("C1")});
}

void TestGlobeMeshView::aMeshLayerAloneIsPicked()
{
    // Owner 2026-12-10 (P6): a 2D mesh layer alone (no results) is drawn in 3D, so what the view
    // names under a pixel is its cell too ("Cell", the index, and the mesh layer), as it names a
    // results layer's cell.
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addMeshLayer());
    QVERIFY2(QTest::qWaitFor(
                 [&] { return h.globe->mesh() && h.globe->mesh()->cellCount == kCells; }, 10000),
             "no mesh snapshot for the mesh layer alone");
    const mesh::MeshResult &mesh = h.meshLayer->mesh();
    const int cell = kCells / 2;
    const mesh::MeshTriangle &triangle = mesh.triangles[cell];
    QPointF center;
    double bed = 0.0;
    int corners = 0;
    for (int v : {triangle.v0, triangle.v1, triangle.v2, triangle.v3}) {
        if (v < 0)
            continue;
        const QPointF &scene = h.meshLayer->m_sceneNodes[v].pt;
        center += QPointF(scene.x(), -scene.y());
        bed += mesh.vertices[v].z;
        ++corners;
    }
    center /= corners;
    bed /= corners;
    h.lookDownAt(center, h.shown(bed), 40.0);
    QTest::qWait(50);
    const std::optional<QPoint> at = h.pixelOf(center, h.shown(bed));
    QVERIFY(at && h.canvas->rect().contains(*at));
    const std::optional<MapSurfacePick> pick = h.pickAt(*at);
    QVERIFY2(pick, "nothing is picked over the mesh layer alone");
    QCOMPARE(pick->elementType, QStringLiteral("Cell"));
    QCOMPARE(pick->name, QString::number(cell));
    QCOMPARE(pick->layer, static_cast<OpenSWMMVisLayer *>(h.meshLayer));
}

void TestGlobeMeshView::meshToolsPickTheBedUnderATerrain()
{
    // Owner 2026-12-10 (P6, "selection of mesh cells, vertices, and edges ... does not even select
    // sometimes"): with a terrain over the mesh At bed elevations, a tilted click's map point was
    // the terrain's, meters along the ray from the bed point under the pixel, so the mesh tools
    // picked another element or nothing. The view now hands them the point of the mesh's own
    // surface under the pixel: the cell, the vertex and the edge drawn there are the picks.
    constexpr double kGround = 20.0;
    constexpr double kTilt = 60.0;
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.addMeshLayer()); // the tools pick through the mesh layer
    QVERIFY(h.waitForMesh());
    QVERIFY(h.showTime(kWetTime));
    const int cell = kCells / 2 + 10;
    const QPointF center = h.centerOf(cell);
    const double bed = h.bedOf(cell);
    QVERIFY2(
        kGround - bed > 5.0,
        qPrintable(QStringLiteral("the terrain is only %1 m over the bed").arg(kGround - bed)));
    const QString dem =
        writeFlatDem(*h.globe, center, QStringLiteral("mesh-tools-flat-20m.tif"), kGround);
    QVERIFY(!dem.isEmpty());
    TerrainDisplayModel *display = h.window->terrainDisplay();
    TerrainSource source;
    source.path = dem;
    source.name = QStringLiteral("flat");
    display->setSource(source);
    // After the terrain: the document's first one takes the mesh on it (a terrain's default).
    display->setMeshPlacement(MeshPlacement::AtBed);
    TerrainTileSource *terrain = h.globe->terrain();
    QVERIFY(terrain);
    QVERIFY2(QTest::qWaitFor([&] { return terrain->probe().ok; }, 10000), "no probe");
    const GeoFrame &frame = *h.globe->frame();
    SceneCameraModel *camera = h.globe->camera();
    Vec3d target;
    QVERIFY(frame.canvasToWorld(center.x(), center.y(), h.shown(bed), target));
    camera->setMode(SceneCameraModel::Mode::Perspective);
    camera->lookAt(target, 60.0, 0.0, kTilt);
    // The terrain's tiles around the cell and under the eye, as the renderer's frames would ask.
    const int zoom = terrain->maxDataZoom();
    QVERIFY(zoom >= 0);
    double eyeX = 0.0;
    double eyeY = 0.0;
    double eyeHeight = 0.0;
    QVERIFY(frame.worldToCanvas(camera->view().eye, eyeX, eyeY, eyeHeight));
    QSet<TileId> tiles;
    for (const QPointF &p :
         {center, center + QPointF(-30.0, -30.0), center + QPointF(30.0, 30.0),
          center + QPointF(-30.0, 30.0), center + QPointF(30.0, -30.0), QPointF(eyeX, eyeY)}) {
        double lon = 0.0;
        double lat = 0.0;
        QVERIFY(frame.canvasToGeodetic(p.x(), p.y(), lon, lat));
        tiles.insert(TilePyramid::tileAt(lon, lat, zoom));
    }
    const QPointF middle(0.5 * camera->view().viewport.width(),
                         0.5 * camera->view().viewport.height());
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     for (const TileId &tile : tiles)
                         (void)terrain->heightTile(tile, true);
                     terrain->endFrame();
                     double x = 0.0;
                     double y = 0.0;
                     double height = 0.0;
                     const std::optional<Vec3d> hit = camera->worldAt(middle);
                     return hit && frame.worldToCanvas(*hit, x, y, height) &&
                            std::abs(height - kGround) < 0.5;
                 },
                 20000),
             "the terrain never reached the 3D view");
    QTRY_VERIFY2(h.globe->mesh() && !h.globe->mesh()->onGround, "the mesh is not at its bed");
    QTest::qWait(100);
    // The ground under the cell center's pixel is well away from the cell: the terrain point is
    // no pick.
    const std::optional<QPointF> at = camera->view().pixelAt(target);
    QVERIFY(at);
    const QPoint pixel(int(std::lround(at->x())), int(std::lround(at->y())));
    QVERIFY(h.globe->rect().contains(pixel));
    {
        const std::optional<Vec3d> ground = camera->worldAt(QPointF(pixel));
        QVERIFY(ground);
        double x = 0.0;
        double y = 0.0;
        double height = 0.0;
        QVERIFY(frame.worldToCanvas(*ground, x, y, height));
        QVERIFY2(std::hypot(x - center.x(), y - center.y()) > 5.0,
                 "the ground under the pixel is at the cell");
    }
    SelectionManager *selection = h.window->selectionManager();
    QVERIFY(selection);
    const QString key = h.meshLayer->sourcePath();

    // The cell under the pixel.
    h.window->activatePick2DCellsTool();
    auto *cells = qobject_cast<MapToolPick2DCells *>(h.globe->activeTool());
    QVERIFY(cells);
    selection->clear();
    click(cells, pixel);
    QVERIFY2(selection->selection() == QSet<SWMMObjectRef>{mesh::MeshObjectRef::cell(key, cell)},
             qPrintable(QStringLiteral("the cell tool selected %1, not cell %2")
                            .arg(describeSelection(selection->selection()))
                            .arg(cell)));

    // Its first vertex, at its own bed.
    const mesh::MeshTriangle &triangle = h.meshLayer->mesh().triangles[cell];
    const int vertex = triangle.v0;
    const auto pixelOfVertex = [&](int v) -> std::optional<QPoint> {
        const QPointF &scene = h.meshLayer->m_sceneNodes[v].pt;
        Vec3d world;
        if (!frame.canvasToWorld(scene.x(), -scene.y(), h.shown(h.meshLayer->mesh().vertices[v].z),
                                 world))
            return std::nullopt;
        const std::optional<QPointF> p = camera->view().pixelAt(world);
        if (!p)
            return std::nullopt;
        return QPoint(int(std::lround(p->x())), int(std::lround(p->y())));
    };
    const std::optional<QPoint> vertexPixel = pixelOfVertex(vertex);
    QVERIFY(vertexPixel && h.globe->rect().contains(*vertexPixel));
    h.window->activateMeshSelectVertexTool();
    auto *vertices = qobject_cast<MapToolMeshSelectVertex *>(h.globe->activeTool());
    QVERIFY(vertices);
    selection->clear();
    click(vertices, *vertexPixel);
    QVERIFY2(selection->selection() ==
                 QSet<SWMMObjectRef>{mesh::MeshObjectRef::vertex(key, vertex)},
             qPrintable(QStringLiteral("the vertex tool selected %1, not vertex %2")
                            .arg(describeSelection(selection->selection()))
                            .arg(vertex)));

    // Its first edge (mesh::edgeEndpoints slot 0), at its midpoint; an interior edge may come back
    // as the neighbor's half, so the endpoints are compared.
    int a = -1;
    int b = -1;
    mesh::edgeEndpoints(triangle, 0, a, b);
    QVERIFY(a >= 0 && b >= 0);
    const QPointF sceneA = h.meshLayer->m_sceneNodes[a].pt;
    const QPointF sceneB = h.meshLayer->m_sceneNodes[b].pt;
    const QPointF edgeMid(0.5 * (sceneA.x() + sceneB.x()), -0.5 * (sceneA.y() + sceneB.y()));
    const double edgeBed =
        0.5 * (h.meshLayer->mesh().vertices[a].z + h.meshLayer->mesh().vertices[b].z);
    Vec3d edgeWorld;
    QVERIFY(frame.canvasToWorld(edgeMid.x(), edgeMid.y(), h.shown(edgeBed), edgeWorld));
    const std::optional<QPointF> edgeAt = camera->view().pixelAt(edgeWorld);
    QVERIFY(edgeAt);
    const QPoint edgePixel(int(std::lround(edgeAt->x())), int(std::lround(edgeAt->y())));
    QVERIFY(h.globe->rect().contains(edgePixel));
    h.window->activateMeshSelectEdgeTool();
    auto *edges = qobject_cast<MapToolMeshSelectEdge *>(h.globe->activeTool());
    QVERIFY(edges);
    selection->clear();
    click(edges, edgePixel);
    QCOMPARE(selection->selection().size(), 1);
    QString layerKey;
    int pickedTri = -1;
    int pickedLocal = -1;
    QVERIFY(mesh::MeshObjectRef::parseEdge(*selection->selection().cbegin(), &layerKey, &pickedTri,
                                           &pickedLocal));
    QVERIFY(pickedTri >= 0 && pickedTri < h.meshLayer->mesh().triangles.size());
    int pa = -1;
    int pb = -1;
    mesh::edgeEndpoints(h.meshLayer->mesh().triangles[pickedTri], pickedLocal, pa, pb);
    QVERIFY2(std::minmax(pa, pb) == std::minmax(a, b),
             qPrintable(QStringLiteral("the edge tool selected edge %1-%2 (cell %3 slot %4), not "
                                       "%5-%6 of cell %7")
                            .arg(pa)
                            .arg(pb)
                            .arg(pickedTri)
                            .arg(pickedLocal)
                            .arg(a)
                            .arg(b)
                            .arg(cell)));
}

void TestGlobeMeshView::imageryFollowsTheGroundToTheMeshBed()
{
    // Owner 2026-12-10 ("imagery should drape over terrain or 2D mesh, whichever is selected as
    // ground"): with the 2D mesh bed the Ground, the scene item tells the renderer to paint the
    // imagery onto the mesh at its bed (GlobeRenderer::FrameInput::meshBedGround), up to the bed's
    // highest displayed point; with the flat plane the tiles keep it.
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    TerrainDisplayModel *display = h.window->terrainDisplay();
    QTRY_VERIFY(display->heightSource() == HeightSource::MeshBed);
    GlobeSceneItem *item = h.globe->sceneItem();
    QTRY_VERIFY2(item->meshBedGround(), "the mesh bed is the Ground, the imagery stays under it");
    const HeightField &field = h.globe->heightField();
    QCOMPARE(item->meshBedTop(), field.maxHeight());
    QVERIFY(item->meshBedTop() > display->baseHeight());
    display->setHeightSource(HeightSource::ReferencePlane);
    QTRY_VERIFY2(!item->meshBedGround(), "the plane is the Ground, the imagery still drapes");
    display->setHeightSource(HeightSource::MeshBed);
    QTRY_VERIFY(item->meshBedGround());
}

void TestGlobeMeshView::aTiltedPickMeetsTheBed()
{
    // R8: the ray meets the bed by iteration. From 60° off straight down, a ray through a point
    // 0.3 m inside the edge of a 2 m cell that faces the eye crosses the mean bed's surface
    // nearer the eye, outside the cell, wherever the cell's bed lies more than 0.025 m below the
    // mean: the pick must re-intersect at the cell's own bed. The exaggeration (10x) spreads the
    // fixture's 0.3 m bed range so the first guess is wrong by more than the margin while the
    // neighbors' beds (0.012 m apart) keep the re-intersection inside the cell.
    constexpr double kExaggeration = 10.0;
    constexpr double kMargin = 0.3;
    constexpr double kRange = 30.0;
    constexpr double kTilt = 60.0;
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    const auto flat = h.globe->mesh();
    h.window->terrainDisplay()->setExaggeration(kExaggeration);
    QVERIFY2(QTest::qWaitFor([&] { return h.globe->mesh() && h.globe->mesh() != flat; }, 5000),
             "the exaggeration rebuilt no mesh");

    const GeoFrame &frame = *h.globe->frame();
    SceneCameraModel *camera = h.globe->camera();
    camera->setMode(SceneCameraModel::Mode::Perspective);

    // The cells whose bed lies furthest below the mean.
    double meanBed = 0.0;
    for (int c = 0; c < kCells; ++c)
        meanBed += h.bedOf(c);
    meanBed /= kCells;
    std::vector<int> cells(kCells);
    for (int c = 0; c < kCells; ++c)
        cells[std::size_t(c)] = c;
    std::sort(cells.begin(), cells.end(), [&](int x, int y) { return h.bedOf(x) < h.bedOf(y); });
    cells.resize(8);
    QVERIFY2(meanBed - h.bedOf(cells.back()) > 0.03,
             qPrintable(QStringLiteral("the fixture's bed is too flat: %1 under the mean")
                            .arg(meanBed - h.bedOf(cells.back()))));

    int tested = 0;
    for (int cell : cells) {
        const QPointF center = h.centerOf(cell);
        const double bed = h.shown(h.bedOf(cell));
        Vec3d target;
        QVERIFY(frame.canvasToWorld(center.x(), center.y(), bed, target));
        camera->lookAt(target, kRange, 0.0, kTilt);
        double eyeX = 0.0;
        double eyeY = 0.0;
        double eyeHeight = 0.0;
        QVERIFY(frame.worldToCanvas(camera->view().eye, eyeX, eyeY, eyeHeight));
        const QPointF toEye = QPointF(eyeX, eyeY) - center;
        // The edge facing the eye: the largest outward-normal component along toEye.
        const std::vector<QPointF> corners = h.cornersOf(cell);
        QCOMPARE(corners.size(), std::size_t(3));
        QPointF edgeMid;
        double best = -1.0;
        double distance = 0.0;
        for (std::size_t i = 0; i < 3; ++i) {
            const QPointF p = corners[i];
            const QPointF q = corners[(i + 1) % 3];
            const QPointF mid = 0.5 * (p + q);
            QPointF normal(q.y() - p.y(), -(q.x() - p.x()));
            if (QPointF::dotProduct(normal, mid - center) < 0.0)
                normal = -normal;
            const double length = std::hypot(normal.x(), normal.y());
            const double facing =
                QPointF::dotProduct(normal, toEye) / (length * std::hypot(toEye.x(), toEye.y()));
            if (facing > best) {
                best = facing;
                edgeMid = mid;
                distance = QPointF::dotProduct(normal, mid - center) / length;
            }
        }
        QVERIFY(distance > kMargin);
        const QPointF inside = center + (edgeMid - center) * ((distance - kMargin) / distance);
        Vec3d point;
        QVERIFY(frame.canvasToWorld(inside.x(), inside.y(), bed, point));
        camera->lookAt(point, kRange, 0.0, kTilt);
        const std::optional<QPoint> pixel = h.pixelOf(inside, bed);
        QVERIFY(pixel);
        const std::optional<MapSurfacePick> pick = h.pickAt(*pixel);
        QVERIFY2(pick && pick->elementType == QStringLiteral("Cell"),
                 qPrintable(QStringLiteral("cell %1: nothing picked").arg(cell)));
        QVERIFY2(pick->name.toInt() == cell,
                 qPrintable(QStringLiteral("cell %1 (bed %2 m under the mean): picked %3")
                                .arg(cell)
                                .arg(meanBed - h.bedOf(cell))
                                .arg(pick->name)));
        ++tested;
    }
    QCOMPARE(tested, 8);
}

void TestGlobeMeshView::identifyNamesTheCell()
{
    // The Identify tool names the cell under the pixel and its depth at the current time: in 3D
    // through the surface's pick, in 2D through the cell under the map point.
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    QVERIFY(h.showTime(kWetTime));
    const int a = h.wetCellFrom(0);
    QVERIFY(a >= 0);
    float depth = 0.0f;
    QVERIFY(h.results->source()->readDepthAt(kWetTime, a, depth));
    QVERIFY(depth > 0.0f);

    OpenSWMMVisMapToolIdentify identify(h.canvas);
    QList<IdentifyResult> got;
    int fired = 0;
    connect(&identify, &OpenSWMMVisMapToolIdentify::identifyResult, &identify,
            [&](const QList<IdentifyResult> &results) {
                got = results;
                ++fired;
            });
    const auto cellResult = [&]() -> std::optional<QVariantMap> {
        for (const IdentifyResult &result : got)
            if (result.layerName == h.results->name() && !result.features.isEmpty())
                return result.features.first();
        return std::nullopt;
    };
    const auto check = [&](const QVariantMap &feature) {
        QCOMPARE(feature.value(QStringLiteral("Type")).toString(), QStringLiteral("Cell"));
        QCOMPARE(feature.value(QStringLiteral("Name")).toInt(), a);
        QCOMPARE(feature.value(QStringLiteral("Cell")).toInt(), a);
        QVERIFY(std::abs(feature.value(QStringLiteral("Depth (m)")).toDouble() - double(depth)) <
                kDepthTolerance);
        QVERIFY(std::abs(feature.value(QStringLiteral("Bed elevation (m)")).toDouble() -
                         h.bedOf(a)) < kDepthTolerance);
        QVERIFY(std::abs(feature.value(QStringLiteral("Water level (m)")).toDouble() -
                         (h.bedOf(a) + double(depth))) < kDepthTolerance);
        QCOMPARE(feature.value(QStringLiteral("Time index")).toInt(), kWetTime);
    };

    // 3D: the pick names the cell under the pixel.
    h.lookDownAt(h.centerOf(a), h.shown(h.bedOf(a)), 60.0);
    h.canvas->setActiveTool(&identify);
    const std::optional<QPoint> pa = h.pixelOfCell(a);
    QVERIFY(pa);
    h.clickAt(*pa);
    QTRY_COMPARE(fired, 1);
    std::optional<QVariantMap> feature = cellResult();
    QVERIFY2(feature, "identify in 3D reported nothing for the 2D results layer");
    check(*feature);

    // 2D: the cell under the map point, with the canvas over the mesh (a pixel a few centimeters).
    h.window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Canvas2D);
    QTest::qWait(50);
    QCOMPARE(identify.canvas(), static_cast<IMapSurface *>(h.canvas));
    double west = std::numeric_limits<double>::max();
    double east = std::numeric_limits<double>::lowest();
    double south = std::numeric_limits<double>::max();
    double north = std::numeric_limits<double>::lowest();
    for (const QPointF &p : h.results->m_sceneVerts) {
        west = std::min(west, p.x());
        east = std::max(east, p.x());
        south = std::min(south, -p.y());
        north = std::max(north, -p.y());
    }
    h.canvas->setExtent(MapExtent(west - 2.0, south - 2.0, east + 2.0, north + 2.0), false);
    QTest::qWait(50);
    const QPointF center = h.centerOf(a);
    int px = 0;
    int py = 0;
    h.canvas->toPixelCoords(center.x(), center.y(), px, py);
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(px, py), QPointF(px, py),
                      h.canvas->mapToGlobal(QPoint(px, py)), Qt::LeftButton, Qt::LeftButton,
                      Qt::NoModifier);
    identify.mousePressEvent(&press);
    QCOMPARE(fired, 2);
    feature = cellResult();
    double mapX = 0.0;
    double mapY = 0.0;
    h.canvas->toMapCoords(px, py, mapX, mapY);
    QVERIFY2(feature, qPrintable(QStringLiteral("identify in 2D reported nothing for the 2D "
                                                "results layer: pixel (%1, %2) is map (%3, %4), "
                                                "cell %5; the center is (%6, %7)")
                                     .arg(px)
                                     .arg(py)
                                     .arg(mapX, 0, 'f', 3)
                                     .arg(mapY, 0, 'f', 3)
                                     .arg(h.results->pickCellAt(QPointF(mapX, -mapY)))
                                     .arg(center.x(), 0, 'f', 3)
                                     .arg(center.y(), 0, 'f', 3)));
    check(*feature);
    h.canvas->setActiveTool(nullptr);
}

void TestGlobeMeshView::zoomingOutOverATallMeshStaysResponsive()
{
    // Owner 2026-12-11 ("sometimes when I zoom in it locks up when I try to zoom out"): the
    // Ground the 2D mesh bed of a mesh layer alone (a GeoPackage mesh, no 2D results), 11.5x, the
    // eye 461 m up and tilted 68 degrees. The view's extent (asked every 50 ms of a gesture) and
    // the zoom-out animation must not stall the GUI thread: each ray the camera casts marches the
    // bed in cell steps, and the bed's lookup must stay a grid lookup, never a scan of the cells.
    Harness h;
    QVERIFY(h.open());
    const MapExtent model = h.window->modelLayer()->extent();
    const double cx = 0.5 * (model.xMin() + model.xMax());
    const double cy = 0.5 * (model.yMin() + model.yMax());
    constexpr int kSide = 250; // 62,500 quads of 10 m around the model
    constexpr double kCell = 10.0;
    mesh::MeshResult result;
    for (int j = 0; j <= kSide; ++j)
        for (int i = 0; i <= kSide; ++i) {
            mesh::MeshVertex vertex;
            vertex.xy = QPointF(cx + (i - kSide / 2.0) * kCell, cy + (j - kSide / 2.0) * kCell);
            vertex.z = 40.0 + 10.0 * std::sin(i / 30.0) * std::cos(j / 30.0);
            result.vertices.append(vertex);
        }
    for (int j = 0; j < kSide; ++j)
        for (int i = 0; i < kSide; ++i) {
            mesh::MeshTriangle quad;
            quad.v0 = j * (kSide + 1) + i;
            quad.v1 = quad.v0 + 1;
            quad.v2 = quad.v1 + kSide + 1;
            quad.v3 = quad.v0 + kSide + 1;
            result.triangles.append(quad);
        }
    h.meshLayer = new SWMM2DMeshLayer(std::move(result), QString(), nullptr);
    h.meshLayer->setSRS(new SpatialReferenceSystem(*h.window->modelLayer()->srs(), h.meshLayer),
                        true);
    h.canvas->addLayer(h.meshLayer, false);
    QCOMPARE(h.meshLayer->triangleCount(), kSide * kSide);
    TerrainDisplayModel *display = h.window->terrainDisplay();
    QTRY_VERIFY(display->meshAvailable());
    display->setHeightSource(HeightSource::MeshBed);
    display->setMeshPlacement(MeshPlacement::AtBed);
    display->setExaggeration(11.5);
    QVERIFY2(h.waitForMesh(), "the view built no mesh for the mesh layer");
    QCOMPARE(h.globe->heightField().kind(), HeightField::SurfaceKind::Mesh);

    // The owner's camera over the mesh.
    Vec3d target;
    QVERIFY(h.globe->frame()->canvasToWorld(cx, cy, h.shown(40.0), target));
    h.globe->camera()->setMode(SceneCameraModel::Mode::Perspective);
    h.globe->camera()->lookAt(target, 461.0, 299.0, 68.0);
    QTest::qWait(200);

    // The extent after a camera change, in one frame's budget.
    h.globe->camera()->lookAt(target, 461.0, 300.0, 68.0); // drops the cached extent
    QElapsedTimer clock;
    clock.start();
    const MapExtent seen = h.globe->extent();
    const qint64 extentMs = clock.elapsed();
    qInfo() << "extent() ms" << extentMs << "extent" << seen.xMin() << seen.yMin() << seen.xMax()
            << seen.yMax();

    // Owner 2026-12-11 (the samples of the lock-up): every hover, mesh label and streak point
    // marches a ray to the bed, a cell pick per step. 300 rays across the view, well under a
    // frame each (the owner's Bellinge mesh had a pick scanning a thousand triangles a step).
    const QRectF viewport(h.globe->rect());
    int hits = 0;
    clock.restart();
    for (int i = 0; i < 300; ++i) {
        const QPointF pixel(viewport.left() + viewport.width() * ((i % 20) + 0.5) / 20.0,
                            viewport.top() + viewport.height() * ((i / 20) + 0.5) / 15.0);
        hits += h.globe->camera()->worldAt(pixel).has_value() ? 1 : 0;
    }
    const qint64 marchMs = clock.elapsed();
    qInfo() << "300 rays to the bed ms" << marchMs << "hits" << hits;

    // The zoom-out animation: the longest gap the event loop saw.
    qint64 worstGapMs = 0;
    QElapsedTimer tick;
    tick.start();
    QTimer pulse;
    pulse.setInterval(5);
    QObject::connect(&pulse, &QTimer::timeout, &pulse,
                     [&] { worstGapMs = std::max<qint64>(worstGapMs, tick.restart()); });
    pulse.start();
    h.globe->zoomOut(2.0);
    QTest::qWait(1500);
    pulse.stop();
    qInfo() << "worst event-loop gap during the zoom-out ms" << worstGapMs;
    QVERIFY2(extentMs < 100, qPrintable(QStringLiteral("extent() took %1 ms").arg(extentMs)));
    QVERIFY2(hits > 100, qPrintable(QStringLiteral("%1 of 300 rays met the bed").arg(hits)));
    QVERIFY2(marchMs < 150,
             qPrintable(QStringLiteral("300 rays to the bed took %1 ms").arg(marchMs)));
    QVERIFY2(worstGapMs < 150,
             qPrintable(QStringLiteral("the zoom-out stalled the GUI for %1 ms").arg(worstGapMs)));
}

namespace
{
// Owner 2026-12-11 (the samples of the lock-up): the mesh bed under a ray is read a cell pick per
// march step, for every mesh label, streak point, hover and extent() of a gesture; the pick must
// stay a grid lookup built for points. A 200 x 200 mesh of 25 m cells (40,000 cells, 80,000
// triangles) centered on the model shows the cost: a pick that scans the cells, or one that walks
// the culling grid's thousand candidates a cell, takes many times the budgets below.
constexpr int kBedSide = 200;
constexpr double kBedCell = 25.0;
constexpr double kBedZ = 12.0;
constexpr int kBedCells = kBedSide * kBedSide;
constexpr int kLatticeSide = 447;     ///< 447 x 447 = 199,809 picks across the bed
constexpr qint64 kRayBudgetMs = 1500; ///< 1,000 rays from the owner's camera
constexpr qint64 kPickBudgetMs = 400; ///< the lattice of direct picks
constexpr int kPickCandidates = 64;   ///< the most triangles a pick grid cell holds

/*! \brief The synthetic bed's south-west corner: the mesh centered on the model. */
QPointF bedOrigin(const Harness &h)
{
    const MapExtent model = h.window->modelLayer()->extent();
    return QPointF(0.5 * (model.xMin() + model.xMax()) - 0.5 * kBedSide * kBedCell,
                   0.5 * (model.yMin() + model.yMax()) - 0.5 * kBedSide * kBedCell);
}

/*! \brief The synthetic bed as a 2D results file (one frame, every cell wet) under the test
 *         output, where a reviewer finds it. */
QString writeBedResults(const Harness &h)
{
    const QString dir = QStringLiteral(SWMMVIS_GLOBE_TEST_OUTPUT) + QStringLiteral("/ray_picks");
    QDir().mkpath(dir);
    return particletrace_fixture::writeResults(dir, QStringLiteral("bed200.2d.h5"), kBedSide,
                                               kBedSide, QPointF(), 1, 60.0, false, bedOrigin(h),
                                               kBedZ, kBedCell)
        .path;
}

/*! \brief The synthetic bed as a 2D mesh layer's cells (flat at kBedZ). */
mesh::MeshResult bedMesh(const Harness &h)
{
    const QPointF origin = bedOrigin(h);
    mesh::MeshResult result;
    for (int j = 0; j <= kBedSide; ++j)
        for (int i = 0; i <= kBedSide; ++i) {
            mesh::MeshVertex vertex;
            vertex.xy = QPointF(origin.x() + i * kBedCell, origin.y() + j * kBedCell);
            vertex.z = kBedZ;
            result.vertices.append(vertex);
        }
    for (int j = 0; j < kBedSide; ++j)
        for (int i = 0; i < kBedSide; ++i) {
            mesh::MeshTriangle quad;
            quad.v0 = j * (kBedSide + 1) + i;
            quad.v1 = quad.v0 + 1;
            quad.v2 = quad.v1 + kBedSide + 1;
            quad.v3 = quad.v0 + kBedSide + 1;
            result.triangles.append(quad);
        }
    return result;
}

/*! \brief The Ground the mesh bed, the mesh at its bed. */
void groundOnTheBed(Harness &h)
{
    TerrainDisplayModel *display = h.window->terrainDisplay();
    QTRY_VERIFY(display->meshAvailable());
    display->setHeightSource(HeightSource::MeshBed);
    display->setMeshPlacement(MeshPlacement::AtBed);
}

struct RayCost {
    int hits = 0;
    qint64 ms = 0;
};

/*! \brief 1,000 rays over the view to the bed, the camera tilted as the owner's 2.5 km from the
 *         bed's middle. */
RayCost thousandRays(Harness &h)
{
    const QPointF origin = bedOrigin(h);
    const QPointF center = origin + QPointF(0.5 * kBedSide * kBedCell, 0.5 * kBedSide * kBedCell);
    Vec3d target;
    if (!h.globe->frame()->canvasToWorld(center.x(), center.y(), h.shown(kBedZ), target))
        return {};
    h.globe->camera()->setMode(SceneCameraModel::Mode::Perspective);
    h.globe->camera()->lookAt(target, 40.0, 2500.0, 68.0);
    QTest::qWait(100);
    const QRectF viewport(h.globe->rect());
    RayCost cost;
    QElapsedTimer clock;
    clock.start();
    for (int i = 0; i < 1000; ++i) {
        const QPointF pixel(viewport.left() + viewport.width() * ((i % 40) + 0.5) / 40.0,
                            viewport.top() + viewport.height() * ((i / 40) + 0.5) / 25.0);
        cost.hits += h.globe->camera()->worldAt(pixel).has_value() ? 1 : 0;
    }
    cost.ms = clock.elapsed();
    return cost;
}

/*! \brief Visits a lattice of points strictly inside the bed's cells (never on an edge) with the
 *         cell each lies in. */
template <typename Visit> void forEachLatticePoint(const QPointF &origin, Visit visit)
{
    for (int j = 0; j < kLatticeSide; ++j)
        for (int i = 0; i < kLatticeSide; ++i) {
            const double u = (i + 0.37) * kBedSide / kLatticeSide;
            const double v = (j + 0.61) * kBedSide / kLatticeSide;
            const int cell = int(v) * kBedSide + int(u);
            visit(QPointF(origin.x() + u * kBedCell, origin.y() + v * kBedCell), cell);
        }
}
} // namespace

void TestGlobeMeshView::raysToTheResultsBedStayAGridLookup()
{
    // With 2D RESULTS the bed is read through SWMM2DResultsLayer::pickCellAt (LayerMeshBed).
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResultsFile(writeBedResults(h), kBedCells));
    groundOnTheBed(h);
    QVERIFY2(h.waitForMesh(), "the view built no mesh for the results layer");
    QCOMPARE(h.globe->heightField().kind(), HeightField::SurfaceKind::Mesh); // the results' bed

    const RayCost rays = thousandRays(h);
    qInfo() << "1000 rays to the results bed ms" << rays.ms << "hits" << rays.hits;
    QVERIFY2(rays.hits > 300,
             qPrintable(QStringLiteral("%1 of 1000 rays met the bed").arg(rays.hits)));
    QVERIFY2(rays.ms < kRayBudgetMs,
             qPrintable(QStringLiteral("1000 rays to the bed took %1 ms").arg(rays.ms)));

    // The pick itself, in the layer's scene coordinates (the canvas CRS, y down): five points
    // inside every cell (its corners' mean, and from there toward each corner) find their own
    // cell, the true cell and never a neighbor, at a rate only a grid built for points gives.
    std::vector<std::pair<QPointF, int>> probes;
    probes.reserve(std::size_t(kBedCells) * 5);
    const auto &cellVertices = h.results->cellVertexIndices();
    const QVector<QPointF> &sceneVertices = h.results->m_sceneVerts;
    for (int cell = 0; cell < kBedCells; ++cell) {
        QPointF mean;
        int n = 0;
        for (int v : cellVertices[std::size_t(cell)])
            if (v >= 0) {
                mean += sceneVertices[v];
                ++n;
            }
        mean /= double(n);
        probes.emplace_back(mean, cell);
        for (int v : cellVertices[std::size_t(cell)])
            if (v >= 0)
                probes.emplace_back(mean * 0.4 + sceneVertices[v] * 0.6, cell);
    }
    int wrong = 0;
    QElapsedTimer clock;
    clock.start();
    for (const auto &[scene, cell] : probes)
        wrong += h.results->pickCellAt(scene) == cell ? 0 : 1;
    const qint64 pickMs = clock.elapsed();
    qInfo() << probes.size() << "picks on the results bed ms" << pickMs;
    QCOMPARE(wrong, 0);
    QVERIFY2(pickMs < kPickBudgetMs,
             qPrintable(QStringLiteral("the lattice of picks took %1 ms").arg(pickMs)));
    // What a pick scans, whatever the machine's speed: the pick grid's cells hold a few dozen
    // triangles at most (the culling grid's, sixteen diagonals wide, about a thousand).
    int worst = 0;
    for (const auto &[scene, cell] : probes) {
        const int *b = nullptr;
        const int *e = nullptr;
        h.results->m_pickGrid.candidatesAtPoint(scene.x(), scene.y(), b, e);
        worst = std::max(worst, int(e - b));
    }
    qInfo() << "most candidates a results pick scans" << worst;
    QVERIFY2(worst <= kPickCandidates,
             qPrintable(QStringLiteral("a pick scanned %1 candidates").arg(worst)));
}

void TestGlobeMeshView::raysToTheMeshLayersBedStayAGridLookup()
{
    // With a 2D MESH LAYER alone (a GeoPackage mesh, no results) the bed is read through
    // SWMM2DMeshLayer::sampleZAt -> locateSceneTriAt.
    Harness h;
    QVERIFY(h.open());
    h.meshLayer = new SWMM2DMeshLayer(bedMesh(h), QString(), nullptr);
    h.meshLayer->setSRS(new SpatialReferenceSystem(*h.window->modelLayer()->srs(), h.meshLayer),
                        true);
    h.canvas->addLayer(h.meshLayer, false);
    QCOMPARE(h.meshLayer->triangleCount(), kBedCells);
    groundOnTheBed(h);
    QVERIFY2(h.waitForMesh(), "the view built no mesh for the mesh layer");
    QCOMPARE(h.globe->heightField().kind(), HeightField::SurfaceKind::Mesh); // the layer's bed

    const RayCost rays = thousandRays(h);
    qInfo() << "1000 rays to the mesh layer's bed ms" << rays.ms << "hits" << rays.hits;
    QVERIFY2(rays.hits > 300,
             qPrintable(QStringLiteral("%1 of 1000 rays met the bed").arg(rays.hits)));
    QVERIFY2(rays.ms < kRayBudgetMs,
             qPrintable(QStringLiteral("1000 rays to the bed took %1 ms").arg(rays.ms)));

    // The lattice in the model's CRS, carried into the layer's scene coordinates (the canvas
    // CRS, y down) before the clock starts.
    OGRSpatialReference modelSrs;
    OGRSpatialReference canvasSrs;
    QCOMPARE(modelSrs.importFromWkt(h.window->modelLayer()->srs()->toWkt().toUtf8().constData()),
             OGRERR_NONE);
    QCOMPARE(canvasSrs.importFromWkt(h.canvas->canvasSRS()->toWkt().toUtf8().constData()),
             OGRERR_NONE);
    modelSrs.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    canvasSrs.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    std::unique_ptr<OGRCoordinateTransformation> toCanvas(
        OGRCreateCoordinateTransformation(&modelSrs, &canvasSrs));
    QVERIFY(toCanvas);
    std::vector<QPointF> probes;
    probes.reserve(std::size_t(kLatticeSide) * kLatticeSide);
    forEachLatticePoint(bedOrigin(h), [&](const QPointF &model, int) {
        double x = model.x();
        double y = model.y();
        if (toCanvas->Transform(1, &x, &y))
            probes.emplace_back(x, -y);
    });
    QCOMPARE(int(probes.size()), kLatticeSide * kLatticeSide);
    int wrong = 0;
    QElapsedTimer clock;
    clock.start();
    for (const QPointF &scene : probes)
        wrong += std::abs(h.meshLayer->sampleZAt(scene.x(), scene.y()) - kBedZ) < 1e-3 ? 0 : 1;
    const qint64 pickMs = clock.elapsed();
    qInfo() << probes.size() << "picks on the mesh layer's bed ms" << pickMs;
    QCOMPARE(wrong, 0);
    QVERIFY2(pickMs < kPickBudgetMs,
             qPrintable(QStringLiteral("the lattice of picks took %1 ms").arg(pickMs)));
    int worst = 0;
    for (const QPointF &scene : probes) {
        const int *b = nullptr;
        const int *e = nullptr;
        h.meshLayer->m_pickGrid.candidatesAtPoint(scene.x(), scene.y(), b, e);
        worst = std::max(worst, int(e - b));
    }
    qInfo() << "most candidates a mesh layer pick scans" << worst;
    QVERIFY2(worst <= kPickCandidates,
             qPrintable(QStringLiteral("a pick scanned %1 candidates").arg(worst)));
}

void TestGlobeMeshView::theFlatFillYieldsToImageryOnTheBed()
{
    // Owner 2026-12-11 ("replace the bed's flat fill with the imagery"): with the mesh bed the
    // Ground and imagery to paint on it (the bundled world, or an imagery layer draped on the
    // Ground), the view builds the mesh layer's colors without its flat fill, so the ground
    // decal's imagery shows on every cell (meshsnapshot's rule, imageryOnTheBedReplacesTheFlatFill);
    // without imagery, or with another Ground, the flat fill paints as before, and a ramp always.
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addMeshLayer());
    auto *fill = h.meshLayer->meshFillSublayer()->fillStyle();
    fill->setUseElevationRamp(false);
    fill->setFillColor(QColor(190, 180, 150));
    TerrainDisplayModel *display = h.window->terrainDisplay();
    display->setWorldBasemap(false);
    QTRY_VERIFY(display->meshAvailable());
    display->setHeightSource(HeightSource::MeshBed);
    display->setMeshPlacement(MeshPlacement::AtBed);
    QVERIFY2(h.waitForMesh(), "the view built no mesh for the mesh layer");
    const auto filled = [&] {
        const std::vector<bool> shown = h.drawnCells();
        return !shown.empty() && std::all_of(shown.begin(), shown.end(), [](bool s) { return s; });
    };
    const auto bare = [&] {
        const std::vector<bool> shown = h.drawnCells();
        return !shown.empty() && std::none_of(shown.begin(), shown.end(), [](bool s) { return s; });
    };
    QTRY_VERIFY2(filled(), "without imagery the flat fill colors not every cell");
    display->setWorldBasemap(true);
    QTRY_VERIFY2(bare(), "with the world on the bed the flat fill still paints");
    display->setWorldBasemap(false);
    QTRY_VERIFY2(filled(), "the world off, the flat fill did not come back");
    auto *tiles = new XYZTileLayer(QStringLiteral("http://127.0.0.1:9/bed/{z}/{x}/{y}.png"));
    h.canvas->addLayer(tiles, false);
    // Owner 2026-12-12: the tree's order counts; this layer lies UNDER the mesh layer, at the
    // bottom (above the mesh it would paint over it: imageryAboveTheMeshLayerGoesOverIt).
    h.canvas->moveLayer(h.canvas->layers().indexOf(tiles), 0, false);
    QTRY_VERIFY2(bare(), "with an imagery layer on the bed the flat fill still paints");
    display->setHeightSource(HeightSource::ReferencePlane);
    QTRY_VERIFY2(filled(), "with the plane the Ground the flat fill did not come back");
    display->setHeightSource(HeightSource::MeshBed);
    QTRY_VERIFY2(bare(), "the mesh bed the Ground again, the flat fill still paints");
    tiles->setVisible(false);
    QTRY_VERIFY2(filled(), "the imagery layer hidden, the flat fill did not come back");
    tiles->setVisible(true);
    QTRY_VERIFY2(bare(), "the imagery layer shown again, the flat fill still paints");
    fill->setUseElevationRamp(true); // the row's own colors stay over the imagery
    QTRY_VERIFY2(filled(), "the elevation ramp did not color the cells over the imagery");
}

void TestGlobeMeshView::imageryLayersLandOnTheirSurfaces()
{
    // I3b (owner 2026-12-11): a layer's "Drape on" is resolved against the Ground into the
    // surfaces its tiles are composed for (BasemapTileSource::Layer::onTiles / onBed): following
    // the Ground, a layer lies on the tiles, and on the bed too when the Ground is the mesh bed;
    // "2D mesh bed" is that same surface (the bed inside the mesh, the plane outside: its
    // tooltip); "Flat plane" the tiles alone (nothing on the bed); "Terrain: X" the tiles while
    // X is the Ground, else nowhere; and with the plane or a terrain the Ground a layer on the
    // mesh bed lies nowhere. The mesh layer's flat fill follows the bed's set
    // (theFlatFillYieldsToImageryOnTheBed).
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addMeshLayer());
    auto *fill = h.meshLayer->meshFillSublayer()->fillStyle();
    fill->setUseElevationRamp(false);
    fill->setFillColor(QColor(190, 180, 150));
    TerrainDisplayModel *display = h.window->terrainDisplay();
    display->setWorldBasemap(false);
    groundOnTheBed(h);
    QVERIFY2(h.waitForMesh(), "the view built no mesh for the mesh layer");
    const QString url = QStringLiteral("http://127.0.0.1:9/surfaces/{z}/{x}/{y}.png");
    auto *tiles = new XYZTileLayer(url);
    h.canvas->addLayer(tiles, false);
    // Owner 2026-12-12: the tree's order counts; this layer lies UNDER the mesh layer, at the
    // bottom.
    h.canvas->moveLayer(h.canvas->layers().indexOf(tiles), 0, false);
    enum Surfaces { Absent = -1, Tiles = 1, Bed = 2, Both = 3 };
    const auto surfaces = [&]() -> int {
        for (const BasemapTileSource::Layer &layer : h.globe->imagery()->layers())
            if (layer.urlTemplate == url)
                return (layer.onTiles ? Tiles : 0) | (layer.onBed ? Bed : 0);
        return Absent;
    };
    const auto filled = [&] {
        const std::vector<bool> shown = h.drawnCells();
        return !shown.empty() && std::all_of(shown.begin(), shown.end(), [](bool s) { return s; });
    };
    const auto bare = [&] {
        const std::vector<bool> shown = h.drawnCells();
        return !shown.empty() && std::none_of(shown.begin(), shown.end(), [](bool s) { return s; });
    };
    using Kind = SceneSurface::Kind;
    QTRY_COMPARE(surfaces(), int(Both));
    QTRY_VERIFY2(bare(), "following the Ground onto the bed, the flat fill still paints");
    tiles->setSceneSurface(SceneSurface{Kind::MeshBed});
    QTRY_COMPARE(surfaces(), int(Both));
    QTRY_VERIFY2(bare(), "on the mesh bed, the flat fill still paints");
    tiles->setSceneSurface(SceneSurface{Kind::FlatPlane});
    QTRY_COMPARE(surfaces(), int(Tiles));
    QTRY_VERIFY2(filled(), "on the flat plane alone, the flat fill did not come back to the bed");
    tiles->setSceneSurface(SceneSurface{Kind::Terrain, QStringLiteral("/dem/elsewhere.tif")});
    QTRY_COMPARE(surfaces(), int(Absent));
    QTRY_VERIFY2(filled(), "on a terrain that is not the Ground, the flat fill did not come back");

    // The plane the Ground: a follower lies on the tiles alone; the bed is no surface.
    tiles->setSceneSurface(SceneSurface{});
    display->setHeightSource(HeightSource::ReferencePlane);
    QTRY_COMPARE(surfaces(), int(Tiles));
    tiles->setSceneSurface(SceneSurface{Kind::MeshBed});
    QTRY_COMPARE(surfaces(), int(Absent));

    // A terrain the Ground: the layer names it before the terrain is probed (until then the
    // Ground is still the plane: nowhere), and lies on the tiles once the probe makes the terrain
    // the Ground, with nothing else changed to resync the imagery (syncMeshBedGround's own
    // reschedule). A follower lies on the tiles too; a layer on another terrain, or on the mesh
    // bed, nowhere.
    const MapExtent model = h.window->modelLayer()->extent(); // no results: the model's center
    const QString dem = writeFlatDem(
        *h.globe, QPointF(0.5 * (model.xMin() + model.xMax()), 0.5 * (model.yMin() + model.yMax())),
        QStringLiteral("imagery-surfaces-flat-20m.tif"), 20.0);
    QVERIFY2(!dem.isEmpty(), "no flat DEM written");
    tiles->setSceneSurface(SceneSurface{Kind::Terrain, dem});
    QTRY_COMPARE(surfaces(), int(Absent));
    TerrainSource source;
    source.path = dem;
    source.name = QStringLiteral("flat");
    display->setSource(source);
    display->setHeightSource(HeightSource::Terrain);
    QVERIFY2(QTest::qWaitFor([&] { return h.globe->terrain()->probe().ok; }, 10000), "no probe");
    QTRY_COMPARE(surfaces(), int(Tiles));
    tiles->setSceneSurface(SceneSurface{});
    QTRY_COMPARE(surfaces(), int(Tiles));
    tiles->setSceneSurface(SceneSurface{Kind::Terrain, QStringLiteral("/dem/elsewhere.tif")});
    QTRY_COMPARE(surfaces(), int(Absent));
    tiles->setSceneSurface(SceneSurface{Kind::MeshBed});
    QTRY_COMPARE(surfaces(), int(Absent));
    tiles->setSceneSurface(SceneSurface{Kind::FlatPlane});
    QTRY_COMPARE(surfaces(), int(Tiles));
}

void TestGlobeMeshView::imageryAboveTheMeshLayerGoesOverIt()
{
    // Owner 2026-12-12 ("when I have a dem raster above the mesh in the treeview, the mesh is
    // rendered first anyway"): the layer tree's order between the mesh source layer and an
    // imagery layer reaches the imagery snapshot (BasemapTileSource::Layer::overMesh) and the
    // scene item (imageryOverMesh): a layer above the mesh is composed into the tiles' image over
    // the mesh, which the renderer paints after the mesh; moved below, it joins the tiles' image
    // under it as before. A layer that lies on no surface under the mesh (the flat plane while
    // the Ground is the mesh bed) is never over it. Over the mesh, a layer no longer lies ON the
    // bed, so the mesh layer's flat fill comes back under it, as 2D shows the fill through a
    // translucent layer (theFlatFillYieldsToImageryOnTheBed is the under case).
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addMeshLayer());
    auto *fill = h.meshLayer->meshFillSublayer()->fillStyle();
    fill->setUseElevationRamp(false);
    fill->setFillColor(QColor(190, 180, 150));
    h.window->terrainDisplay()->setWorldBasemap(false);
    QVERIFY2(h.waitForMesh(), "the view built no mesh for the mesh layer");
    const QString url = QStringLiteral("http://127.0.0.1:9/over/{z}/{x}/{y}.png");
    auto *tiles = new XYZTileLayer(url);
    h.canvas->addLayer(tiles, false); // lands at the bottom of its category (rasters)
    const auto overMesh = [&]() -> int {
        for (const BasemapTileSource::Layer &layer : h.globe->imagery()->layers())
            if (layer.urlTemplate == url)
                return layer.overMesh ? 1 : 0;
        return -1;
    };
    const auto filled = [&] {
        const std::vector<bool> shown = h.drawnCells();
        return !shown.empty() && std::all_of(shown.begin(), shown.end(), [](bool s) { return s; });
    };
    const auto bare = [&] {
        const std::vector<bool> shown = h.drawnCells();
        return !shown.empty() && std::none_of(shown.begin(), shown.end(), [](bool s) { return s; });
    };
    const auto move = [&](bool below) {
        const QList<OpenSWMMVisLayer *> &all = h.canvas->layers();
        h.canvas->moveLayer(all.indexOf(tiles), below ? all.indexOf(h.meshLayer) : all.size() - 1,
                            false);
    };
    QTRY_COMPARE(overMesh(), 0); // added, it lies under the mesh layer
    move(false);                 // dragged to the top of the tree: above the mesh layer
    QTRY_COMPARE(overMesh(), 1);
    QTRY_VERIFY(h.globe->sceneItem()->imageryOverMesh());
    move(true);
    QTRY_COMPARE(overMesh(), 0);
    QTRY_VERIFY(!h.globe->sceneItem()->imageryOverMesh());
    move(false);
    QTRY_COMPARE(overMesh(), 1);
    QTRY_VERIFY(h.globe->sceneItem()->imageryOverMesh());

    // The Ground the mesh bed: on the flat plane alone the layer lies under the bed, never over
    // the mesh; following the Ground it is over it, and the flat fill paints under it; moved
    // below the mesh it lies on the bed, and the flat fill yields to it (I3).
    groundOnTheBed(h);
    QVERIFY2(h.waitForMesh(), "the view built no mesh on the bed");
    tiles->setSceneSurface(SceneSurface{SceneSurface::Kind::FlatPlane});
    QTRY_COMPARE(overMesh(), 0);
    QTRY_VERIFY2(filled(), "on the plane under the bed, the flat fill does not paint");
    tiles->setSceneSurface(SceneSurface{});
    QTRY_COMPARE(overMesh(), 1);
    QTRY_VERIFY2(filled(), "over the mesh, the flat fill yielded to the layer");
    move(true);
    QTRY_COMPARE(overMesh(), 0);
    QTRY_VERIFY2(bare(), "under the mesh on the bed, the flat fill still paints");
}

void TestGlobeMeshView::aMeshLayerAloneIsDrawn()
{
    // P5.5 (R2): a 2D mesh layer without results shows its own cells in its cell row's colors
    // (the default Terrain fill: every cell drawn) with its edge row; results added over it take
    // the mesh and keep the mesh layer's fill under their dry cells; hiding the results brings
    // the mesh layer's own mesh back, hiding the mesh layer removes it.
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addMeshLayer());
    QVERIFY2(h.waitForMesh(), "the view built no mesh for the 2D mesh layer");
    const auto alone = h.globe->mesh();
    QCOMPARE(alone->cellCount, kCells);
    // S4: bare at its bed, drawn by the locator.
    QVERIFY2(!alone->onGround && alone->ownDepth, "the mesh layer is not bare at its bed");
    QCOMPARE(alone->vertexCount(), std::size_t(0));
    QCOMPARE(alone->geomRevision, h.meshLayer->geomRevision());
    QVERIFY2(!alone->skirt.empty(), "no skirt");
    const auto aloneColors = h.globe->meshColors();
    QCOMPARE(aloneColors->cellCount, kCells);
    QCOMPARE(aloneColors->time, -1);
    QVERIFY2(std::all_of(aloneColors->colors.cbegin(), aloneColors->colors.cend(),
                         [](quint32 c) { return (c >> 24) == 255u; }),
             "a cell of the mesh fill is not drawn");
    // Owner 2026-12-12: the layer's opacity scales the cells' alpha as it does in 2D (3D read
    // only whether it was zero); the geometry stays.
    const auto everyAlpha = [&](int alpha) {
        const auto colors = h.globe->meshColors();
        return colors && colors->cellCount == kCells &&
               std::all_of(colors->colors.cbegin(), colors->colors.cend(),
                           [alpha](quint32 c) { return int(c >> 24) == alpha; });
    };
    h.meshLayer->setOpacity(0.5);
    QVERIFY2(QTest::qWaitFor([&] { return everyAlpha(128); }, 5000),
             "the mesh layer's opacity left the cells' alpha");
    QCOMPARE(h.globe->mesh(), alone);
    h.meshLayer->setOpacity(1.0);
    QVERIFY2(QTest::qWaitFor([&] { return everyAlpha(255); }, 5000),
             "the cells did not come back whole");

    // Its edges follow its edge row.
    auto *edges = h.meshLayer->meshEdgeSublayer();
    QVERIFY(edges);
    edges->setVisible(true);
    edges->setOpacity(1.0);
    edges->edgeStyle()->setLineWidthPx(1.5);
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     const auto colors = h.globe->meshColors();
                     return colors && colors->edgeWidth == 1.5;
                 },
                 5000),
             "the edges do not follow the edge row");
    edges->setVisible(false);
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     const auto colors = h.globe->meshColors();
                     return colors && colors->edgeWidth == 0.0;
                 },
                 5000),
             "hidden edges are drawn");

    // Results over it take the mesh; the first frame is dry, so every cell shows the mesh fill.
    QVERIFY(h.addResults());
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     const auto mesh = h.globe->mesh();
                     const auto colors = h.globe->meshColors();
                     return mesh && mesh != alone && colors && colors->time >= 0;
                 },
                 10000),
             "the results did not take the mesh");
    QVERIFY(h.showTime(0));
    QVERIFY2(std::abs(h.globe->mesh()->meanHeight - alone->meanHeight) < 1e-6,
             qPrintable(QStringLiteral("the results stand at %1 m, the mesh layer at %2 m")
                            .arg(h.globe->mesh()->meanHeight)
                            .arg(alone->meanHeight)));
    const auto dry = h.globe->meshColors();
    for (int c = 0; c < kCells; ++c)
        QVERIFY2(
            dry->colors[std::size_t(c)] == aloneColors->colors[std::size_t(c)],
            qPrintable(QStringLiteral("dry cell %1 shows %2, the mesh fill %3")
                           .arg(c)
                           .arg(dry->colors[std::size_t(c)], 8, 16, QLatin1Char('0'))
                           .arg(aloneColors->colors[std::size_t(c)], 8, 16, QLatin1Char('0'))));

    // Hiding the results brings the mesh layer's own mesh back; hiding it removes the mesh.
    h.results->setVisible(false);
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     const auto colors = h.globe->meshColors();
                     return h.globe->mesh() && colors && colors->time == -1;
                 },
                 5000),
             "the mesh layer did not come back");
    QCOMPARE(h.globe->mesh()->cellCount, kCells);
    h.meshLayer->setVisible(false);
    QVERIFY2(QTest::qWaitFor([&] { return !h.globe->mesh(); }, 5000), "the mesh stayed");
    QVERIFY(!h.globe->meshColors());
}

void TestGlobeMeshView::aTileUnderTheMeshReplacesIt()
{
    // Owner 2026-12-08 (the mesh on the terrain, D4): with a terrain chosen, a height tile stored
    // under the mesh re-places it on the terrain: a flat 50 m raster's mesh (its beds are about
    // 10 m) stands at 50 m before any tile (the datum, the DEM's minimum) and once a tile over the
    // mesh is in the cache, as a frame would ask for it. S2 (B3): the geometry on the ground
    // carries no vertices; the tile re-places the locator's bands, which hold 50 m under every
    // leaf.
    constexpr double kGround = 50.0;
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    const GeoFrame &frame = *h.globe->frame();
    QVERIFY(frame.isGlobe());
    std::vector<std::pair<double, double>> lonLat;
    for (const QPointF &p : h.results->m_sceneVerts) {
        double lon = 0.0;
        double lat = 0.0;
        QVERIFY(frame.canvasToGeodetic(p.x(), -p.y(), lon, lat));
        lonLat.emplace_back(lon, lat);
    }
    QVERIFY(!lonLat.empty());
    // A flat Float32 GeoTIFF in WGS84, half a degree each way around the mesh.
    const double west = std::floor(lonLat.front().first) - 0.5;
    const double north = std::ceil(lonLat.front().second) + 0.5;
    const QString path =
        QStringLiteral(SWMMVIS_GLOBE_TEST_OUTPUT) + QStringLiteral("/drape-flat-50m.tif");
    {
        GDALAllRegister();
        GDALDriver *driver = GetGDALDriverManager()->GetDriverByName("GTiff");
        QVERIFY(driver);
        constexpr int kPixels = 400; // 0.005 degrees each
        GDALDataset *ds =
            driver->Create(path.toUtf8().constData(), kPixels, kPixels, 1, GDT_Float32, nullptr);
        QVERIFY(ds);
        double transform[6] = {west, 2.0 / kPixels, 0.0, north, 0.0, -2.0 / kPixels};
        ds->SetGeoTransform(transform);
        OGRSpatialReference wgs84;
        wgs84.importFromEPSG(4326);
        char *wkt = nullptr;
        wgs84.exportToWkt(&wkt);
        ds->SetProjection(wkt);
        CPLFree(wkt);
        std::vector<float> heights(std::size_t(kPixels) * kPixels, float(kGround));
        const CPLErr written = ds->GetRasterBand(1)->RasterIO(
            GF_Write, 0, 0, kPixels, kPixels, heights.data(), kPixels, kPixels, GDT_Float32, 0, 0);
        GDALClose(ds);
        QCOMPARE(written, CE_None);
    }
    TerrainSource source;
    source.path = path;
    source.name = QStringLiteral("flat");
    h.window->terrainDisplay()->setSource(source);
    TerrainTileSource *terrain = h.globe->terrain();
    QVERIFY(terrain);
    QVERIFY2(QTest::qWaitFor([&] { return terrain->probe().ok; }, 10000), "no probe");
    const auto standsAt = [&](double ground) { return bandsHold(*h.globe, ground); };
    // The terrain is known and no tile of it is cached yet: the mesh follows the displayed
    // surface, now the datum plane at the DEM's minimum (D1 + datum, owner 2026-12-09),
    // kGround for a flat raster; the tile stored from now on keeps it there.
    QVERIFY2(QTest::qWaitFor([&] { return standsAt(kGround); }, 5000),
             qPrintable(QStringLiteral("before any tile the mesh does not stand at the datum %1 m "
                                       "by its locator's bands (or it still carries triangles)")
                            .arg(kGround)));
    const int zoom = terrain->maxDataZoom();
    QVERIFY(zoom >= 0);
    QSet<TileId> tiles;
    for (const auto &[lon, lat] : lonLat)
        tiles.insert(TilePyramid::tileAt(lon, lat, zoom));
    for (const TileId &tile : tiles)
        terrain->heightTile(tile, true);
    terrain->endFrame();
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     for (const TileId &tile : tiles)
                         if (!terrain->heightTile(tile, false))
                             return false;
                     return true;
                 },
                 10000),
             "the tiles over the mesh never came");
    const auto onTheGround = [&] { return standsAt(kGround); };
    QVERIFY2(QTest::qWaitFor(onTheGround, 5000),
             qPrintable(QStringLiteral("with its tiles in, the mesh does not stand on the terrain "
                                       "at %1 m by its locator's bands")
                            .arg(kGround)));
}

void TestGlobeMeshView::theViewDrivesTheStreaks()
{
    // P5.8c: while the 3D view is shown with the results' Flow Streaks row on, the view runs the
    // particles (its own 16 ms timer) and draws their trails on the water, new ones as they move;
    // the 2D canvas's flow timer stays off under it, so the particles do not run twice as fast.
    // The row hidden, the view's timer stops and no trail is drawn. Back on the 2D map, the
    // view's timer stops and the canvas's runs them again.
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    QVERIFY(h.showTime(kWetTime));
    h.lookDownAt(h.centerOf(kCells / 2), h.bedOf(kCells / 2), 120.0);
    auto *streaks = h.results->flowStreakSublayer();
    QVERIFY(streaks);
    QTimer *viewTimer = h.globe->findChild<QTimer *>(QStringLiteral("globeStreakTimer"));
    QTimer *canvasTimer = h.canvas->findChild<QTimer *>(QStringLiteral("flowAnimationTimer"));
    QVERIFY(canvasTimer);
    streaks->setVisible(true);
    QVERIFY(h.results->flowStreaksEnabled() && h.results->flowAnimationActive());
    // The canvas still paints under the view now and then (a resize, a dialog closing); its
    // paint restarts its flow timer when the streaks move.
    h.canvas->repaint();
    QTest::qWait(200);
    QVERIFY2(!canvasTimer->isActive(), "the 2D canvas runs the particles under the 3D view");
    QVERIFY2(viewTimer, "the 3D view has no streak timer");
    QTRY_VERIFY(viewTimer->isActive());
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     const auto s = h.globe->meshStreaks();
                     return s && s->pieces > 0;
                 },
                 10000),
             "no trail drawn");
    QVERIFY(h.globe->sceneItem()->meshStreaks() == h.globe->meshStreaks());
    const auto piecesHash = [](const MeshStreaksSnapshot &s) {
        Fnv f;
        for (const MeshStreakChunk &chunk : s.chunks)
            f.mix(quint64(
                qHashBits(chunk.pieces.data(), chunk.pieces.size() * sizeof(MeshStreakPiece))));
        return f.h;
    };
    const quint64 first = piecesHash(*h.globe->meshStreaks());
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     const auto s = h.globe->meshStreaks();
                     return s && piecesHash(*s) != first;
                 },
                 3000),
             "the trails stood still");

    // Owner 2026-12-09 ("The flashing behaviour for the streaks that were previously addressed in
    // the 2D are back"; "appears only during animation"): a step's particles come some ticks after
    // the step, and meanwhile the last trails stay drawn, as 2D keeps its old coherent pair.
    // Sampled every few milliseconds through two steps.
    for (const int time : {kWetTime - 1, kWetTime}) {
        h.results->setCurrentTimeIndex(time);
        QElapsedTimer clock;
        clock.start();
        int gaps = 0;
        int samples = 0;
        while (clock.elapsed() < 1500) {
            QTest::qWait(4);
            ++samples;
            if (!h.globe->meshStreaks())
                ++gaps;
        }
        QVERIFY2(gaps == 0, qPrintable(QStringLiteral("no trail drawn at %1 of %2 samples after "
                                                      "the step to %3")
                                           .arg(gaps)
                                           .arg(samples)
                                           .arg(time)));
    }

    streaks->setVisible(false);
    QTRY_VERIFY(!viewTimer->isActive());
    QVERIFY(!h.globe->meshStreaks());
    QVERIFY(!h.globe->sceneItem()->meshStreaks());

    streaks->setVisible(true);
    QTRY_VERIFY(viewTimer->isActive());
    h.window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Canvas2D);
    // At once: a tick more would run the particles beside the canvas's own clock.
    QVERIFY2(!viewTimer->isActive(), "the view's streak timer still runs on the 2D map");
    QTRY_VERIFY2(canvasTimer->isActive(), "back in 2D the canvas does not run the particles");
}

void TestGlobeMeshView::everyMeshRowPropertyReachesThe3DView_data()
{
    // One data row per sub-layer row of the 2D results layer and of the mesh layer.
    QTest::addColumn<QString>("layerKind");
    QTest::addColumn<QString>("rowId");
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.addMeshLayer());
    for (OpenSWMM::Render::ISublayer *row : h.results->sublayers())
        if (row && row->style())
            QTest::newRow(qPrintable(QStringLiteral("results ") + row->id()))
                << QStringLiteral("results") << row->id();
    for (OpenSWMM::Render::ISublayer *row : h.meshLayer->sublayers())
        if (row && row->style())
            QTest::newRow(qPrintable(QStringLiteral("mesh ") + row->id()))
                << QStringLiteral("mesh") << row->id();
}

void TestGlobeMeshView::everyMeshRowPropertyReachesThe3DView()
{
    // Phase E (2026-12-09), mesh side: every writable Q_PROPERTY of a 2D row's style changes
    // what the 3D view draws (Scene3D: the mesh, its cell colors and edges, the water's look,
    // the vertex markers, the arrows, the streaks), or sits in allowedMeshReason() with why. The
    // matrix goes to tests/output/globe3d/p6/styles/style-matrix-3d-mesh.txt.
    QFETCH(QString, layerKind);
    QFETCH(QString, rowId);
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.addMeshLayer());
    QVERIFY(h.waitForMesh());
    QVERIFY(h.waitForWater());
    QVERIFY(h.showTime(kWetTime));
    // Near enough for the vertex markers (2D's gate), once the view has re-sampled.
    h.lookDownAt(h.centerOf(kCells / 2), h.bedOf(kCells / 2), kNearRange);
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     const auto v = h.globe->meshVertices();
                     return v && !v->gated;
                 },
                 5000),
             "the view never re-sampled near the mesh");
    using OpenSWMM::Render::ISublayer;
    ISublayer *row = nullptr;
    const QList<ISublayer *> rows =
        layerKind == QLatin1String("results") ? h.results->sublayers() : h.meshLayer->sublayers();
    for (ISublayer *candidate : rows)
        if (candidate && candidate->id() == rowId)
            row = candidate;
    QVERIFY2(row && row->style(), "the layer lost the row");
    OpenSWMM::Render::SublayerStyle *style = row->style();
    const QString styleClass =
        QString::fromLatin1(style->metaObject()->className()).section(QStringLiteral("::"), -1);
    const bool wasVisible = row->isVisible();
    row->setVisible(true);
    // The cells carry one set of edges (the results' row, else the mesh layer's; pendingFor): the
    // mesh layer's edge row is checked with the results' row hidden.
    OpenSWMM::Render::ISublayer *resultsEdges = h.results->meshEdgeSublayer();
    const bool hideResultsEdges = layerKind == QLatin1String("mesh") &&
                                  styleClass == QLatin1String("MeshEdgeStyle") && resultsEdges;
    const bool resultsEdgesWereVisible = resultsEdges && resultsEdges->isVisible();
    if (hideResultsEdges)
        resultsEdges->setVisible(false);

    const auto look = [&] {
        Scene3D s = Scene3D::of(*h.globe);
        s.streaks = false; // the trails move every tick (P5.8c): theirs to test, not the matrix's
        return s;
    };
    const auto until = [&](const std::function<bool(const Scene3D &)> &done, int ms) {
        Scene3D now = look();
        QElapsedTimer clock;
        clock.start();
        while (!done(now) && clock.elapsed() < ms) {
            QTest::qWait(30);
            now = look();
        }
        return now;
    };
    const auto steady = [&](int samples = 60) {
        Scene3D last = look();
        for (int i = 0; i < samples; ++i) {
            QTest::qWait(30);
            const Scene3D now = look();
            if (now == last)
                return now;
            last = now;
        }
        return last;
    };

    const QString root = QStringLiteral(SWMMVIS_GLOBE_TEST_OUTPUT);
    const QString matrixDir =
        root.left(root.indexOf(QStringLiteral("/globe3d/"))) + QStringLiteral("/globe3d/p6/styles");
    QDir().mkpath(matrixDir);
    static bool started = false; // the first data row starts the file
    QFile matrix(matrixDir + QStringLiteral("/style-matrix-3d-mesh.txt"));
    QVERIFY(matrix.open(QIODevice::WriteOnly | QIODevice::Text |
                        (started ? QIODevice::Append : QIODevice::Truncate)));
    QTextStream out(&matrix);
    if (!started)
        out << "3D view style matrix, mesh rows (everyMeshRowPropertyReachesThe3DView, "
            << QDateTime::currentDateTime().toString(Qt::ISODate) << ", time " << kWetTime << ")\n"
            << "row | property | reaches | from -> to\n"
            << "reaches: mesh / cells / water / vertices / arrows = that part of the scene "
               "changed (the streaks move every tick and are not compared); none = nothing "
               "changed (allowed: with the reason; UNEXPECTED otherwise); gate = the settings "
               "the property counts under, opened for its nudge\n";
    started = true;
    out << "\n[" << layerKind << " " << rowId << "] " << row->displayName() << " (" << styleClass
        << ")" << (hideResultsEdges ? " with the results' edge row hidden" : "") << "\n";

    QStringList failures;
    int reaching = 0;
    int allowed = 0;
    Scene3D baseline = steady();
    const QMetaObject *meta = style->metaObject();
    for (int p = QObject::staticMetaObject.propertyCount(); p < meta->propertyCount(); ++p) {
        const QMetaProperty property = meta->property(p);
        if (!property.isWritable())
            continue;
        const QString name = QLatin1String(property.name());
        const QString reason = allowedMeshReason(layerKind, rowId, styleClass, name);
        const QVariant original = property.read(style);
        QVariantList candidates;
        for (const QString &key : meshKeyCandidates(styleClass, name))
            if (key != original.toString())
                candidates << key;
        if (candidates.isEmpty())
            candidates = meshNudgesFor(property, original);
        // The property's gate (meshGatesFor) opens before the nudge and closes after it, the
        // baseline following both.
        const QList<QPair<QByteArray, QVariant>> gates = meshGatesFor(layerKind, styleClass, name);
        QVariantList gateOriginals;
        for (const auto &gate : gates) {
            gateOriginals << style->property(gate.first.constData());
            QVERIFY2(style->setProperty(gate.first.constData(), gate.second),
                     qPrintable(name + QStringLiteral(" gate ") + QString::fromLatin1(gate.first)));
        }
        const Scene3D ungated = baseline;
        if (!gates.isEmpty()) {
            // The gate itself changes the scene (arrows appear, a range moves): settle on it
            // briefly; the per-row budget is 30 s.
            until([&](const Scene3D &s) { return !(s == ungated); }, 700);
            baseline = steady(15);
        }
        QString how;
        QString note;
        if (candidates.isEmpty())
            note = QStringLiteral("no nudge for ") + QLatin1String(property.typeName());
        for (const QVariant &candidate : candidates) {
            QVERIFY2(property.write(style, candidate), qPrintable(name));
            const Scene3D changed = until([&](const Scene3D &s) { return !(s == baseline); }, 700);
            const QString reaches = differs3D(baseline, changed);
            QVERIFY2(property.write(style, original), qPrintable(name));
            const Scene3D back = until([&](const Scene3D &s) { return s == baseline; }, 2500);
            if (!(back == baseline))
                baseline = steady();
            note = describeValue(original) + QStringLiteral(" -> ") + describeValue(candidate);
            if (!reaches.isEmpty()) {
                how = reaches;
                break;
            }
        }
        if (!gates.isEmpty()) {
            QStringList gateNames;
            for (int g = 0; g < gates.size(); ++g) {
                QVERIFY2(style->setProperty(gates[g].first.constData(), gateOriginals[g]),
                         qPrintable(name));
                gateNames << QString::fromLatin1(gates[g].first) + QLatin1Char('=') +
                                 describeValue(gates[g].second);
            }
            const Scene3D back = until([&](const Scene3D &s) { return s == ungated; }, 2500);
            baseline = back == ungated ? back : steady();
            note +=
                QStringLiteral(" (gate ") + gateNames.join(QStringLiteral(", ")) + QLatin1Char(')');
        }
        if (how.isEmpty()) {
            if (candidates.isEmpty()) {
                how = QStringLiteral("none allowed: ") + note;
                ++allowed;
            } else if (reason.isEmpty()) {
                how = QStringLiteral("none UNEXPECTED");
                failures << rowId + QLatin1Char('.') + name;
            } else {
                how = QStringLiteral("none allowed: ") + reason;
                ++allowed;
            }
        } else {
            ++reaching;
            if (!reason.isEmpty())
                how +=
                    QStringLiteral(" (allow-listed, yet it reaches: ") + reason + QLatin1Char(')');
        }
        out << "  " << name << " | " << how << " | " << note << "\n";
    }
    out << "\n"
        << rowId << ": " << reaching << " properties reach the 3D view, " << allowed
        << " allowed with a reason, " << failures.size() << " unexpected\n";
    row->setVisible(wasVisible);
    if (hideResultsEdges)
        resultsEdges->setVisible(resultsEdgesWereVisible);
    QVERIFY2(failures.isEmpty(), qPrintable(failures.join(QStringLiteral(", "))));
}

QTEST_MAIN(TestGlobeMeshView)
namespace
{

/*!
 * \brief Scalability S5e: whether two water surfaces hold the same triangles at the same places,
 *        bit for bit (their revisions aside: every build has its own).
 */
bool sameWater(const WaterSnapshot &a, const WaterSnapshot &b)
{
    const auto same = [](const Vec3d &p, const Vec3d &q) {
        return p.x == q.x && p.y == q.y && p.z == q.z;
    };
    if (a.vertexCount != b.vertexCount || a.geomRevision != b.geomRevision ||
        a.heightScale != b.heightScale || a.metersPerUnit != b.metersPerUnit ||
        !same(a.east, b.east) || !same(a.north, b.north) || a.chunks.size() != b.chunks.size())
        return false;
    for (std::size_t c = 0; c < a.chunks.size(); ++c) {
        const WaterChunk &p = a.chunks[c];
        const WaterChunk &q = b.chunks[c];
        if (!same(p.anchor, q.anchor) || !same(p.up, q.up) || p.planar.x() != q.planar.x() ||
            p.planar.y() != q.planar.y() || p.vertices.size() != q.vertices.size() ||
            std::memcmp(p.vertices.data(), q.vertices.data(),
                        p.vertices.size() * sizeof(WaterVertex)) != 0)
            return false;
    }
    return true;
}

/*! \brief Whether two levels hold the same bytes (NaN marks no water, so == will not do). */
bool sameTexels(const WaterLevelsSnapshot &a, const WaterLevelsSnapshot &b)
{
    return a.texels.size() == b.texels.size() &&
           std::memcmp(a.texels.data(), b.texels.data(), a.texels.size() * sizeof(float)) == 0;
}

} // namespace

void TestGlobeMeshView::theWaterFollowsTheCells()
{
    // P5.7d: beside the mesh, the view publishes the results' water: the display fan and the
    // current step's levels, drawn by the scene item with the row's look.
    Harness h;
    QVERIFY(h.open());
    QVERIFY(!h.globe->water());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    QVERIFY2(h.waitForWater(), "the view published no water");
    const auto water = h.globe->water();
    const auto levels = h.globe->waterLevels();
    QCOMPARE(water->geomRevision, h.results->geomRevision());
    QCOMPARE(water->vertexCount, int(h.results->vertexBedElevations().size()));
    QCOMPARE(levels->vertexCount, water->vertexCount);
    QCOMPARE(levels->time, h.results->currentTimeIndex());
    QVERIFY2(levels->wetCells > 0, "no wet cell at the current time");
    // The cells' depths: the levels the layer gives now, and water at a wet cell's corners.
    QVERIFY(sameTexels(*levels, *buildWaterLevels(*h.results)));
    const int wet = h.wetCellFrom(0);
    QVERIFY(wet >= 0);
    for (int v : h.results->cellVertexIndices()[std::size_t(wet)])
        if (v >= 0)
            QCOMPARE(levels->texels[std::size_t(v) * 4 + 3], 1.0f);
    GlobeSceneItem *item = h.globe->sceneItem();
    QVERIFY(item->water() == water);
    QVERIFY(item->waterLevels() == levels);
    QVERIFY(item->waterLook() == buildWaterLook(*h.results));
    QCOMPARE(item->waterLook().deep, h.results->waterSurfaceSublayer()->waterStyle()->deepColor());
}

void TestGlobeMeshView::theWaterComesWithItsGeometry()
{
    // Scalability S5e (2026-12-13): the water's surface (every display triangle placed on the
    // globe, a coordinate transform a vertex) was built on the GUI thread, in the pass that adopts
    // a geometry: at 10M cells most of that pass, 2-4 s. It needs only the topology and the relief
    // the geometry's job has: built beside the geometry from them, off the GUI thread, it comes
    // with the geometry or after it (theGeometryLandsBeforeItsWater).
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    QVERIFY2(h.waitForWater(), "the view published no water");
    QVERIFY2(h.globe->mesh()->ownDepth, "the mesh is not bare at its bed");
    QVERIFY2(h.globe->waterFromJob(), "the first display's water was built in the view's pass");
    QCOMPARE(h.globe->waterGuiBuilds(), quint64(0));
    QVERIFY2(sameWater(*h.globe->water(),
                       *buildWaterSnapshot(*h.results, *h.globe->frame(), &h.globe->heightField())),
             "the job's water is not the one the view's pass builds");
    QVERIFY(h.globe->sceneItem()->water() == h.globe->water());

    // A new relief: the geometry's job builds the water again, for it; none in the view's pass.
    TerrainDisplayModel *display = h.window->terrainDisplay();
    const auto first = h.globe->water();
    const quint64 jobBuilds = h.globe->waterJobBuilds();
    display->setExaggeration(display->display().exaggeration + 2.0);
    QTRY_VERIFY2(h.globe->water() && h.globe->water() != first, "no water for the new relief");
    QVERIFY(h.globe->waterFromJob());
    QCOMPARE(h.globe->waterJobBuilds(), jobBuilds + 1);
    QCOMPARE(h.globe->waterGuiBuilds(), quint64(0));
    QTRY_VERIFY(!h.globe->waterPending());
    QVERIFY(h.globe->water()->heightScale != first->heightScale);
    QVERIFY2(sameWater(*h.globe->water(),
                       *buildWaterSnapshot(*h.results, *h.globe->frame(), &h.globe->heightField())),
             "the new relief's water is not the one the view's pass builds");
    QTRY_VERIFY(h.globe->sceneItem()->water() == h.globe->water());

    // The row hidden: a geometry's job builds none. Shown again, the view's pass builds it.
    OpenSWMM::Render::WaterSurfaceSublayer *row = h.results->waterSurfaceSublayer();
    row->setVisible(false);
    QTRY_VERIFY(!h.globe->water());
    const auto shown = h.globe->mesh();
    const quint64 builds = h.globe->meshGeometryBuilds();
    display->setExaggeration(display->display().exaggeration + 1.0);
    QTRY_VERIFY2(h.globe->meshGeometryBuilds() == builds + 1 && h.globe->mesh() != shown,
                 "no geometry for the new relief");
    QCOMPARE(h.globe->waterJobBuilds(), jobBuilds + 1);
    QVERIFY(!h.globe->water() && !h.globe->waterFromJob() && !h.globe->waterPending());
    row->setVisible(true);
    QTRY_VERIFY2(h.globe->water(), "the row shown again has no water");
    QCOMPARE(h.globe->waterGuiBuilds(), quint64(1));
    QVERIFY(!h.globe->waterFromJob());
    QVERIFY(sameWater(*h.globe->water(),
                      *buildWaterSnapshot(*h.results, *h.globe->frame(), &h.globe->heightField())));
}

void TestGlobeMeshView::theGeometryLandsBeforeItsWater()
{
    // Scalability S5e (2026-12-13): built in the geometry's job after the geometry, the water
    // (a coordinate transform a vertex, seconds at 10M cells) held the geometry back: at 10M quads
    // it landed 3-8 s later than without the water. Built beside it, as the locator, it does not:
    // every pool thread held, one let go runs the geometry's job, which queues the locator and the
    // water behind a second hold. The view adopts the geometry with its water pending, the same
    // cells keeping the water they show, and builds none itself; let go, the water lands.
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    QVERIFY2(h.waitForWater(), "the view published no water");
    QTRY_VERIFY(h.globe->meshLocator() && !h.globe->meshLocatorPending() &&
                !h.globe->waterPending());
    QVERIFY2(h.globe->mesh()->ownDepth, "the mesh is not bare at its bed");
    TerrainDisplayModel *display = h.window->terrainDisplay();
    const auto shown = h.globe->mesh();
    const auto water = h.globe->water();
    const quint64 builds = h.globe->meshGeometryBuilds();
    const quint64 waterBuilds = h.globe->waterJobBuilds();

    QThreadPool *pool = QThreadPool::globalInstance();
    const int threads = pool->maxThreadCount();
    QSemaphore gate;
    QSemaphore gate2;
    std::atomic<int> held{0};
    std::atomic<bool> held2{false};
    const auto cleanup = qScopeGuard([&] { // every hold let go and done before the gates go
        gate.release(threads);
        gate2.release();
        pool->waitForDone(10000);
    });
    for (int i = 0; i < threads; ++i)
        pool->start([&] {
            held.fetch_add(1);
            gate.acquire();
        });
    QVERIFY2(QTest::qWaitFor([&] { return held.load() == threads; }, 10000),
             "the pool's threads were not all held");
    display->setExaggeration(display->display().exaggeration + 2.0);
    QTRY_VERIFY2(h.globe->meshGeometryBuilds() == builds + 1, "no geometry build started");
    QCOMPARE(h.globe->waterJobBuilds(), waterBuilds + 1);
    pool->start([&] {
        held2 = true;
        gate2.acquire();
    });
    gate.release(1); // one thread: the geometry's job, then the second hold
    QTRY_VERIFY2(held2.load(), "the second hold never ran");
    QTRY_VERIFY2(h.globe->mesh() && h.globe->mesh() != shown, "the geometry never landed");
    QVERIFY2(h.globe->waterPending(), "the geometry waited for its water");
    QVERIFY2(h.globe->water() == water, "the same cells lost the water they showed");
    QCOMPARE(h.globe->waterGuiBuilds(), quint64(0));

    gate.release(threads - 1);
    gate2.release();
    QTRY_VERIFY2(!h.globe->waterPending() && h.globe->water() != water,
                 "the water built beside the geometry never landed");
    QVERIFY(h.globe->waterFromJob());
    QCOMPARE(h.globe->waterGuiBuilds(), quint64(0));
    QVERIFY(h.globe->water()->heightScale != water->heightScale);
    QVERIFY2(sameWater(*h.globe->water(),
                       *buildWaterSnapshot(*h.results, *h.globe->frame(), &h.globe->heightField())),
             "the water that landed is not the one the view's pass builds");
    QTRY_VERIFY(h.globe->sceneItem()->water() == h.globe->water());
    QTRY_VERIFY2(h.globe->waterLevels() &&
                     h.globe->sceneItem()->waterLevels() == h.globe->waterLevels(),
                 "the water that landed has no levels");
}

void TestGlobeMeshView::aStepChangesTheWaterLevelsOnly()
{
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    QVERIFY(h.waitForWater());
    const auto water = h.globe->water();
    const auto before = h.globe->waterLevels();
    const int to = before->time == 0 ? 1 : 0;
    h.results->setCurrentTimeIndex(to);
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     const auto levels = h.globe->waterLevels();
                     return levels && levels->time == to;
                 },
                 5000),
             "the step changed no levels");
    const auto after = h.globe->waterLevels();
    QVERIFY2(h.globe->water() == water, "the step rebuilt the surface");
    QVERIFY(h.globe->sceneItem()->water() == water);
    QVERIFY(h.globe->sceneItem()->waterLevels() == after);
    QVERIFY2(!sameTexels(*after, *before), "the levels are the same as before the step");
    QVERIFY(sameTexels(*after, *buildWaterLevels(*h.results)));
    // A style edit reaches the item and leaves the levels.
    h.results->waterSurfaceSublayer()->waterStyle()->setWaterType(
        OpenSWMM::Render::WaterSurfaceStyle::Floodwater);
    QVERIFY2(
        QTest::qWaitFor(
            [&] { return h.globe->sceneItem()->waterLook().deep == QColor(77, 56, 31); }, 5000),
        "the style did not reach the scene item");
    QVERIFY2(h.globe->waterLevels() == after, "a style edit rebuilt the levels");
    QVERIFY2(h.globe->water() == water, "a style edit rebuilt the surface");
}

void TestGlobeMeshView::aStepsLevelsLandAfterIt()
{
    // Scalability S5e (2026-12-13): the water's levels (each vertex's depth and velocity, from
    // the wet cells around it) were built in the view's pass at every step: 0.6 s of the GUI
    // thread at 10M cells, while animating and in live runs. A worker builds them; the pass
    // shows the levels it has until the step's land. One job at a time, and nothing dropped
    // (the Particle Tracking session's live-mode rule): a step while one builds starts none, and
    // when it lands the last step's levels follow. Every pool thread held, the job waits queued.
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    QVERIFY(h.waitForWater());
    QTRY_VERIFY(!h.globe->waterPending() && !h.globe->waterLevelsPending());
    const auto water = h.globe->water();
    const auto before = h.globe->waterLevels();
    const int from = before->time;
    const int to = from == 0 ? 1 : 0;
    const quint64 jobs = h.globe->waterLevelsJobBuilds();

    QThreadPool *pool = QThreadPool::globalInstance();
    const int threads = pool->maxThreadCount();
    QSemaphore gate;
    std::atomic<int> held{0};
    const auto cleanup = qScopeGuard([&] { // every hold let go and done before the gate goes
        gate.release(threads);
        pool->waitForDone(10000);
    });
    for (int i = 0; i < threads; ++i)
        pool->start([&] {
            held.fetch_add(1);
            gate.acquire();
        });
    QVERIFY2(QTest::qWaitFor([&] { return held.load() == threads; }, 10000),
             "the pool's threads were not all held");
    h.results->setCurrentTimeIndex(to);
    QTRY_VERIFY2(h.globe->waterLevelsPending() ||
                     (h.globe->waterLevels() && h.globe->waterLevels()->time == to),
                 "the step reached no levels");
    QVERIFY2(h.globe->waterLevelsPending(), "the step's levels were built in the view's pass");
    QCOMPARE(h.globe->waterLevelsJobBuilds(), jobs + 1);
    QVERIFY2(h.globe->waterLevels() == before, "the levels shown went before the step's landed");
    QVERIFY(h.globe->sceneItem()->waterLevels() == before);

    // Back to where it was while the job waits: none started; the last step's levels follow.
    h.results->setCurrentTimeIndex(from);
    QTRY_COMPARE(h.results->currentTimeIndex(), from);
    QTest::qWait(300); // the view's pass for the step
    QCOMPARE(h.globe->waterLevelsJobBuilds(), jobs + 1);
    gate.release(threads);
    QTRY_VERIFY2(!h.globe->waterLevelsPending() && h.globe->waterLevels() &&
                     h.globe->waterLevels()->time == from && h.globe->waterLevels() != before,
                 "the last step's levels never landed");
    QCOMPARE(h.globe->waterLevelsJobBuilds(), jobs + 2);
    QVERIFY2(sameTexels(*h.globe->waterLevels(), *buildWaterLevels(*h.results)),
             "the levels that landed are not the step's");
    QTRY_VERIFY(h.globe->sceneItem()->waterLevels() == h.globe->waterLevels());
    QVERIFY2(h.globe->water() == water, "a step rebuilt the surface");
}

void TestGlobeMeshView::aReliefChangeKeepsTheLevels()
{
    // Scalability S5e (2026-12-13): the levels are the step's, a vertex each, built on a worker:
    // a new water of the same cells (here a relief change) keeps them, so the water does not go
    // while they would be built again; and none is: the step is the same.
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    QVERIFY(h.waitForWater());
    QTRY_VERIFY(!h.globe->waterPending() && !h.globe->waterLevelsPending());
    const auto water = h.globe->water();
    const auto levels = h.globe->waterLevels();
    const quint64 jobs = h.globe->waterLevelsJobBuilds();
    TerrainDisplayModel *display = h.window->terrainDisplay();
    display->setExaggeration(display->display().exaggeration + 2.0);
    QTRY_VERIFY2(h.globe->water() && h.globe->water() != water && !h.globe->waterPending(),
                 "the relief change built no water");
    QVERIFY(h.globe->water()->heightScale != water->heightScale);
    QVERIFY2(h.globe->waterLevels() == levels, "the relief change dropped the cells' levels");
    QVERIFY(h.globe->sceneItem()->waterLevels() == levels);
    QTest::qWait(300); // the view's passes after it
    QCOMPARE(h.globe->waterLevelsJobBuilds(), jobs);
    QVERIFY(h.globe->waterLevels() == levels);
}

void TestGlobeMeshView::aZoomed2DRegionLeavesThe3DWhole()
{
    // Scalability S5e (2026-12-14): a 2D Canvas zoomed into a large mesh (over 250,000 cells) fits
    // its frames for the region in view (setHydraulicView, asked by the 2D results renderer each
    // time it draws); a regional frame clears every cell outside the region. The 3D view shows the
    // whole mesh: while it shows the layer, it holds the layer's frames whole, and the 2D Canvas
    // gets its region back when it draws again. OPENSWMM_REGIONAL_SURFACE brings a small fixture
    // into the regime: a 60 x 60 square mesh (7,200 cells, make_synthetic_2d_project.py --side 60
    // --frames 6), so a corner's region with its 16-ring halo leaves most of the mesh outside it.
    const QByteArray previous = qgetenv("OPENSWMM_REGIONAL_SURFACE");
    qputenv("OPENSWMM_REGIONAL_SURFACE", "1");
    const auto restore = qScopeGuard([previous] {
        if (previous.isNull())
            qunsetenv("OPENSWMM_REGIONAL_SURFACE");
        else
            qputenv("OPENSWMM_REGIONAL_SURFACE", previous);
    });
    constexpr int kRegionalCells = 7200;
    Harness h;
    QVERIFY(h.open());
    QVERIFY(
        h.addResultsFile(QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")))
                             .filePath(QStringLiteral("globe3d_mesh_regional/mesh2d.2d.h5")),
                         kRegionalCells, true));
    QVERIFY(h.waitForMesh());
    QVERIFY(h.waitForWater());
    const auto levelsAt = [&](int time) {
        return QTest::qWaitFor(
            [&] {
                const auto levels = h.globe->waterLevels();
                return levels && levels->time == time && !h.globe->waterLevelsPending() &&
                       h.results->currentTimeIndex() == time && !h.results->surfaceBusy();
            },
            10000);
    };
    const auto wetCells = [&] {
        const auto levels = h.globe->waterLevels();
        return levels ? levels->wetCells : -1;
    };
    const auto regionShown = [&] {
        return QTest::qWaitFor(
            [&] { return h.results->regionalHydraulicsPublished() && !h.results->surfaceBusy(); },
            10000);
    };
    const auto regionState = [&] {
        return QStringLiteral("region %1 cells, published %2, %3 rejected fits, last error %4 m")
            .arg(h.results->hydraulicRegionCellCount())
            .arg(h.results->regionalHydraulicsPublished())
            .arg(h.results->regionalSurfaceFallbackCount())
            .arg(h.results->regionalSurfaceError());
    };
    // The wet step's water over the whole mesh.
    h.results->setCurrentTimeIndex(kWetTime);
    QVERIFY(levelsAt(kWetTime));
    const int whole = wetCells();
    QVERIFY2(whole > 0, "no wet cells at the wet step");

    // The 2D Canvas zoomed into a corner of the mesh: its draws ask for the corner's region.
    h.window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Canvas2D);
    const QRectF box = h.results->m_sceneBBox; // the scene's y is the map's, inverted
    const QRectF corner(box.topLeft(), QSizeF(box.width() * 0.1, box.height() * 0.1));
    h.canvas->setExtent(MapExtent(corner.left(), -corner.bottom(), corner.right(), -corner.top()),
                        false);
    QVERIFY2(regionShown(),
             qPrintable(QStringLiteral("the 2D Canvas never showed its region's frame: ") +
                        regionState()));
    const std::size_t region = h.results->hydraulicRegionCellCount();
    QVERIFY2(region > 0 && region < std::size_t(kRegionalCells),
             qPrintable(QStringLiteral("the zoom took no region (%1 cells of %2)")
                            .arg(region)
                            .arg(kRegionalCells)));

    // Back in the 3D view, the wet step's water is the whole mesh's, at once and after a step:
    // levels built after the switch (the 3D view's, from before, are the whole mesh's already).
    const auto before = h.globe->waterLevels();
    h.window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Scene3D);
    QVERIFY2(
        QTest::qWaitFor(
            [&] {
                const auto levels = h.globe->waterLevels();
                return levels && levels != before && levels->time == kWetTime &&
                       levels->wetCells == whole && !h.globe->waterLevelsPending() &&
                       !h.results->surfaceBusy();
            },
            10000),
        qPrintable(QStringLiteral("the 3D water of the wet step covers %1 wet cells, the whole "
                                  "mesh's %2 (the 2D region: %3 cells; regional frame %4)")
                       .arg(wetCells())
                       .arg(whole)
                       .arg(region)
                       .arg(h.results->regionalHydraulicsPublished())));
    QVERIFY2(!h.results->regionalSurfaceAllowed(),
             "the 3D view showing the layer leaves it free to fit regions");
    // The 2D results renderer may still ask while the 3D view shows: no region.
    h.results->setHydraulicView(corner, 400.0 / corner.width());
    QCOMPARE(h.results->hydraulicRegionCellCount(), std::size_t(0));
    h.results->setCurrentTimeIndex(kWetTime - 1);
    QVERIFY(levelsAt(kWetTime - 1));
    h.results->setCurrentTimeIndex(kWetTime);
    QVERIFY(levelsAt(kWetTime));
    QCOMPARE(wetCells(), whole);
    QVERIFY(!h.results->regionalHydraulicsPublished());

    // A results layer the 3D view stops showing is free; shown again, it is held again.
    h.results->setVisible(false);
    QVERIFY2(QTest::qWaitFor([&] { return h.results->regionalSurfaceAllowed(); }, 5000),
             "the 3D view still holds a layer it no longer shows");
    h.results->setVisible(true);
    QVERIFY2(QTest::qWaitFor([&] { return !h.results->regionalSurfaceAllowed(); }, 5000),
             "the 3D view showing the layer again leaves it free to fit regions");

    // Back on the 2D Canvas, its next draw asks for the same corner and gets its region again.
    h.window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Canvas2D);
    QVERIFY2(h.results->regionalSurfaceAllowed(),
             "the 3D view, hidden, still holds the layer's frames whole");
    QVERIFY2(regionShown(),
             qPrintable(QStringLiteral("the 2D Canvas never showed its region's frame again: ") +
                        regionState()));
    QCOMPARE(h.results->hydraulicRegionCellCount(), region);
}

void TestGlobeMeshView::aSlopeRestyleReachesTheView()
{
    // S5e E3'(b) (2026-12-14): the view's colors carry the results' slope emphasis as a rule (no
    // stroke per edge); a restyle (the wide color) reaches the view, which takes the new rule.
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    const auto colors = h.globe->meshColors();
    QVERIFY2(colors->slopeStrokes.on && colors->edgeColors.empty(),
             "the fixture's edges draw no slope rule");
    const QColor wide(30, 200, 90);
    const quint32 rgb =
        quint32(wide.red()) | quint32(wide.green()) << 8 | quint32(wide.blue()) << 16;
    QVERIFY((colors->slopeStrokes.wideColor & 0xffffffu) != rgb);
    h.results->meshEdgeSublayer()->edgeStyle()->setWideColor(wide);
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     const auto now = h.globe->meshColors();
                     return now && now->slopeStrokes.on &&
                            (now->slopeStrokes.wideColor & 0xffffffu) == rgb;
                 },
                 5000),
             "the view kept the old slope rule");
}

void TestGlobeMeshView::theWaterRowStylesAndHidesIt()
{
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    QVERIFY(h.waitForWater());
    OpenSWMM::Render::WaterSurfaceSublayer *row = h.results->waterSurfaceSublayer();
    GlobeSceneItem *item = h.globe->sceneItem();
    row->setOpacity(0.4);
    QVERIFY2(
        QTest::qWaitFor([&] { return std::abs(item->waterLook().opacity - 0.4) < 1e-9; }, 5000),
        "the row's opacity did not reach the scene item");
    row->setVisible(false);
    QVERIFY2(QTest::qWaitFor([&] { return !h.globe->water() && !h.globe->waterLevels(); }, 5000),
             "the water stayed");
    QVERIFY(!item->water() && !item->waterLevels());
    QVERIFY2(h.globe->mesh() && h.globe->meshColors(), "hiding the water hid the cells");
    row->setVisible(true);
    QVERIFY2(h.waitForWater(), "the water did not come back");
    QVERIFY(item->water() == h.globe->water());
    // Hiding the layer takes the water with the cells.
    h.results->setVisible(false);
    QVERIFY2(QTest::qWaitFor([&] { return !h.globe->water() && !item->water(); }, 5000),
             "the water outlived its layer");
}

void TestGlobeMeshView::animateRunsTheWaterClock()
{
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    QVERIFY(h.waitForWater());
    GlobeSceneItem *item = h.globe->sceneItem();
    OpenSWMM::Render::WaterSurfaceStyle *style = h.results->waterSurfaceSublayer()->waterStyle();
    QVERIFY(style->animate());
    const double start = item->waterTime();
    QVERIFY2(QTest::qWaitFor([&] { return item->waterTime() > start + 0.2; }, 3000),
             "the water's clock does not run");

    // Off: the clock stands.
    style->setAnimate(false);
    QTest::qWait(100);
    const double stopped = item->waterTime();
    QTest::qWait(300);
    QCOMPARE(item->waterTime(), stopped);

    // On again: it runs on from there (no jump back), and stands while the view is hidden.
    style->setAnimate(true);
    QVERIFY2(QTest::qWaitFor([&] { return item->waterTime() != stopped; }, 3000),
             "the clock did not restart");
    QVERIFY2(
        item->waterTime() > stopped && item->waterTime() < stopped + 0.5,
        qPrintable(
            QStringLiteral("stood at %1, restarted at %2").arg(stopped).arg(item->waterTime())));
    h.window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Canvas2D);
    QVERIFY(!h.globe->isShownOverCanvas());
    QTest::qWait(100);
    const double hidden = item->waterTime();
    QTest::qWait(300);
    QCOMPARE(item->waterTime(), hidden);
}

void TestGlobeMeshView::drawOverTerrainShowsTheTerrainUnderTheWater()
{
    // P5.7e (option B, an illustration): the cells give way to the terrain, so the DEM and its
    // imagery show under the water and cut it; the water keeps the mesh bed's depths.
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addMeshLayer());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    QVERIFY(h.waitForWater());
    GlobeSceneItem *item = h.globe->sceneItem();
    QVERIFY(item->meshColors() == h.globe->meshColors());
    const auto water = h.globe->water();
    const auto levels = h.globe->waterLevels();
    OpenSWMM::Render::WaterSurfaceSublayer *row = h.results->waterSurfaceSublayer();
    QVERIFY(!row->waterStyle()->drawOverTerrain());

    row->waterStyle()->setDrawOverTerrain(true);
    QVERIFY2(QTest::qWaitFor([&] { return !item->meshColors(); }, 5000), "the cells still draw");
    QVERIFY(h.globe->water() == water && item->water() == water);
    QVERIFY(h.globe->waterLevels() == levels && item->waterLevels() == levels);
    // The view keeps the cells (picking and Identify read them).
    QVERIFY(h.globe->mesh() && h.globe->meshColors());

    row->waterStyle()->setDrawOverTerrain(false);
    QVERIFY2(QTest::qWaitFor([&] { return item->meshColors() == h.globe->meshColors(); }, 5000),
             "the cells did not come back");

    // Without the water there is nothing to illustrate: the cells draw.
    row->waterStyle()->setDrawOverTerrain(true);
    QVERIFY(QTest::qWaitFor([&] { return !item->meshColors(); }, 5000));
    row->setVisible(false);
    QVERIFY2(QTest::qWaitFor(
                 [&] { return item->meshColors() && item->meshColors() == h.globe->meshColors(); },
                 5000),
             "with the water hidden the cells stayed hidden");
}

void TestGlobeMeshView::meshVerticesFollowTheirRows()
{
    // P5.8a: markers at the vertices the view sees, from the results' "Mesh Vertices" row and
    // the mesh layer's vertex rows, once the cells are large on the screen (2D's gate).
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addMeshLayer());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    auto *meshRow = h.meshLayer->meshNodeSublayer();
    auto *row = h.results->meshNodeSublayer();
    QVERIFY(meshRow && row);
    meshRow->setVisible(false); // shown by default; the results' row first, alone
    QVERIFY2(QTest::qWaitFor([&] { return !h.globe->meshVertices(); }, 5000),
             "markers with no vertex row shown");
    const int cell = kCells / 2;

    // Far away the gate holds them back.
    h.lookDownAt(h.centerOf(cell), h.bedOf(cell), 2000.0);
    row->setVisible(true);
    row->setOpacity(1.0);
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     const auto v = h.globe->meshVertices();
                     return v && v->gated && v->count == 0;
                 },
                 5000),
             "far away the markers are not held back");

    // Near: the vertices in view, not all 441.
    h.lookDownAt(h.centerOf(cell), h.bedOf(cell), kNearRange);
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     const auto v = h.globe->meshVertices();
                     return v && !v->gated && v->count > 0;
                 },
                 5000),
             "near, no markers");
    const auto near = h.globe->meshVertices();
    QVERIFY2(near->count < int(h.results->m_sceneVerts.size()),
             qPrintable(QStringLiteral("%1 markers of %2 vertices: the view's footprint is not "
                                       "culled")
                            .arg(near->count)
                            .arg(h.results->m_sceneVerts.size())));
    QVERIFY(h.globe->sceneItem()->meshVertices() == near);
    const int one = near->count;

    // The mesh layer's row adds its own; each row hidden takes its own away.
    meshRow->setVisible(true);
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     const auto v = h.globe->meshVertices();
                     return v && v->count == 2 * one;
                 },
                 5000),
             "the mesh layer's row added no markers");
    row->setVisible(false);
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     const auto v = h.globe->meshVertices();
                     return v && v->count == one;
                 },
                 5000),
             "the results' row hidden left its markers");
    meshRow->setVisible(false);
    QVERIFY2(QTest::qWaitFor([&] { return !h.globe->meshVertices(); }, 5000),
             "markers with every vertex row hidden");
    QVERIFY(!h.globe->sceneItem()->meshVertices());
}

namespace
{

/*! \brief A row by its position from the tree's root, and its label, so a reset cannot lose it. */
struct RowRef {
    std::vector<int> path;
    QString label;
};

std::vector<RowRef> rowRefs(LayerTreeModel *m)
{
    std::vector<RowRef> out;
    for (const QPersistentModelIndex &row : checkableRows(m)) {
        RowRef ref;
        for (QModelIndex at = row; at.isValid(); at = at.parent())
            ref.path.insert(ref.path.begin(), at.row());
        ref.label = rowPath(row);
        out.push_back(std::move(ref));
    }
    return out;
}

QModelIndex resolve(LayerTreeModel *m, const RowRef &ref, bool sameLabel = false)
{
    QModelIndex at;
    for (int r : ref.path) {
        if (m->canFetchMore(at))
            m->fetchMore(at);
        at = m->index(r, 0, at);
        if (!at.isValid())
            return {};
    }
    return !sameLabel || rowPath(at) == ref.label ? at : QModelIndex();
}

/*!
 * \brief Toggles every checkable row and back. A row must change what \p look sees (unless
 *        pendingFor names why not yet) and toggling it back must restore it exactly. A display
 *        row is toggled with its result row shown. Writes the table to \p file.
 */
template <typename Look, typename Differs>
QStringList toggleEveryRow(LayerTreeModel *m, Look look, Differs differs, bool in3D,
                           const QString &file)
{
    using Seen = decltype(look());
    const auto settle = [&](const auto &until) {
        Seen now = look();
        QElapsedTimer clock;
        clock.start();
        while (!until(now) && clock.elapsed() < 2500) {
            QTest::qWait(30);
            now = look();
        }
        return now;
    };
    const auto steady = [&] {
        Seen last = look();
        for (int i = 0; i < 100; ++i) {
            QTest::qWait(30);
            const Seen now = look();
            if (now == last)
                return now;
            last = now;
        }
        return last;
    };
    QStringList failures;
    QStringList report{QStringLiteral("row | was | changed | restored | not yet")};
    for (const RowRef &ref : rowRefs(m)) {
        // The label too: a row's name may carry its displays ("— filled contours").
        QModelIndex row = resolve(m, ref, true);
        if (!row.isValid()) {
            failures << ref.label + QStringLiteral(": the tree lost the row");
            continue;
        }
        QModelIndex owner;
        if (m->isDisplayIndex(row) &&
            row.parent().data(Qt::CheckStateRole).toInt() != Qt::Checked) {
            owner = row.parent();
            m->setData(owner, Qt::Checked, Qt::CheckStateRole);
            row = resolve(m, ref);
        }
        const QString pending = pendingFor(m, row, in3D);
        const Seen before = steady();
        const bool checked = row.data(Qt::CheckStateRole).toInt() == Qt::Checked;
        m->setData(row, checked ? Qt::Unchecked : Qt::Checked, Qt::CheckStateRole);
        const Seen after =
            pending.isEmpty() ? settle([&](const Seen &s) { return !(s == before); }) : steady();
        row = resolve(m, ref);
        if (row.isValid())
            m->setData(row, checked ? Qt::Checked : Qt::Unchecked, Qt::CheckStateRole);
        const Seen back = settle([&](const Seen &s) { return s == before; });
        if (owner.isValid()) {
            const QModelIndex o = resolve(m, ref).parent();
            if (o.isValid())
                m->setData(o, Qt::Unchecked, Qt::CheckStateRole);
            steady();
        }
        const QString changed = differs(before, after);
        const bool restored = back == before;
        report << QStringLiteral("%1 | %2 | %3 | %4 | %5")
                      .arg(ref.label, checked ? QStringLiteral("on") : QStringLiteral("off"),
                           changed.isEmpty() ? QStringLiteral("NOTHING") : changed,
                           restored ? QStringLiteral("yes")
                                    : QStringLiteral("NO (%1)").arg(differs(before, back)),
                           pending);
        if (pending.isEmpty() && changed.isEmpty())
            failures << ref.label + QStringLiteral(": turning it ") +
                            (checked ? QStringLiteral("off") : QStringLiteral("on")) +
                            QStringLiteral(" changed nothing");
        if (!restored)
            failures << ref.label + QStringLiteral(": not restored (") + differs(before, back) +
                            QLatin1Char(')');
    }
    QDir().mkpath(QFileInfo(file).absolutePath());
    QFile out(file);
    if (out.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
        out.write(report.join(QLatin1Char('\n')).toUtf8() + "\n");
    for (const QString &line : report)
        qInfo().noquote() << line;
    return failures;
}

/*! \brief Vertices a scene-graph tree draws (zero-opacity and blocked subtrees left out). */
int drawnVertices(QSGNode *root)
{
    int n = 0;
    std::vector<QSGNode *> pending{root};
    while (!pending.empty()) {
        QSGNode *node = pending.back();
        pending.pop_back();
        if (!node || node->isSubtreeBlocked())
            continue;
        if (node->type() == QSGNode::OpacityNodeType &&
            static_cast<QSGOpacityNode *>(node)->opacity() <= 0.0)
            continue;
        if (node->type() == QSGNode::GeometryNodeType)
            if (const QSGGeometry *geo = static_cast<QSGGeometryNode *>(node)->geometry())
                n += geo->vertexCount();
        for (QSGNode *c = node->firstChild(); c; c = c->nextSibling())
            pending.push_back(c);
    }
    return n;
}

const QString kRowsOut = QStringLiteral(SWMMVIS_GLOBE_TEST_OUTPUT "/rows");

} // namespace

void TestGlobeMeshView::meshArrowsFollowTheirRow()
{
    // P5.8b: the velocity row's arrows with its Arrows display on, in the view's footprint; a step
    // and a settled camera rebuild them; the display or the row off removes them; the scene item
    // holds what the view built.
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    QVERIFY(h.showTime(kWetTime));
    auto *row = h.results->velocityResultSublayer();
    QVERIFY(row);
    auto *style = row->vectorStyle();
    style->setArrows(false); // the fixture's row shows its streaks only
    row->setVisible(true);
    row->setOpacity(1.0);
    QVERIFY2(QTest::qWaitFor([&] { return !h.globe->meshArrows(); }, 5000),
             "arrows with the row's Arrows off");
    const int cell = kCells / 2;
    h.lookDownAt(h.centerOf(cell), h.bedOf(cell), kNearRange);
    style->setArrows(true);
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     const auto a = h.globe->meshArrows();
                     return a && a->count > 0;
                 },
                 5000),
             "no arrows with the row's Arrows on");
    const auto first = h.globe->meshArrows();
    QVERIFY(h.globe->sceneItem()->meshArrows() == first);

    // A step: the earlier frame's arrows.
    QVERIFY(h.showTime(kWetTime - 1));
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     const auto a = h.globe->meshArrows();
                     return a && a != first && hashOf(*a) != hashOf(*first);
                 },
                 5000),
             "a step left the arrows");
    const auto stepped = h.globe->meshArrows();

    // The camera settled over another part of the mesh: the arrows there.
    const int other = cell / 4;
    h.lookDownAt(h.centerOf(other), h.bedOf(other), kNearRange);
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     const auto a = h.globe->meshArrows();
                     return a && hashOf(*a) != hashOf(*stepped);
                 },
                 5000),
             "the view moved and the arrows stayed");

    style->setArrows(false);
    QVERIFY2(QTest::qWaitFor([&] { return !h.globe->meshArrows(); }, 5000),
             "arrows with the row's Arrows turned off");
    style->setArrows(true);
    QVERIFY(QTest::qWaitFor([&] { return h.globe->meshArrows() != nullptr; }, 5000));
    row->setVisible(false);
    QVERIFY2(QTest::qWaitFor([&] { return !h.globe->meshArrows(); }, 5000),
             "arrows with the row hidden");
    QVERIFY(!h.globe->sceneItem()->meshArrows());
}

void TestGlobeMeshView::everyRowTogglesThe2DMap()
{
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.addMeshLayer());
    QVERIFY(h.waitForMesh());
    QVERIFY(h.showTime(kWetTime));
    h.window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Canvas2D);
    QTest::qWait(100);
    LayerTreePanel tree;
    tree.setCanvas(h.canvas);
    Map2D map;
    map.attach(h);
    QVERIFY2(map.draw().streaks, "the 2D map's streak pass is off with the velocity row's on");
    const QStringList failures = toggleEveryRow(
        tree.model(), [&] { return map.draw(); }, differs2D, false,
        kRowsOut + QStringLiteral("/row-toggles-2d.txt"));
    QVERIFY2(failures.isEmpty(), qPrintable(failures.join(QLatin1Char('\n'))));
}

void TestGlobeMeshView::everyRowTogglesThe3DView()
{
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.addMeshLayer());
    QVERIFY(h.waitForMesh());
    QVERIFY(h.waitForWater());
    QVERIFY(h.showTime(kWetTime));
    // P5.8a: near enough for the vertex markers (2D's gate), once the view has re-sampled.
    h.lookDownAt(h.centerOf(kCells / 2), h.bedOf(kCells / 2), kNearRange);
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     const auto v = h.globe->meshVertices();
                     return v && !v->gated && v->count > 0;
                 },
                 5000),
             "no vertex markers near the mesh");
    // The first row's state is read next: a streak that arrived after it would never match.
    QVERIFY2(QTest::qWaitFor([&] { return h.globe->meshStreaks() != nullptr; }, 10000),
             "no flow streaks on the mesh");
    LayerTreePanel tree;
    tree.setCanvas(h.canvas);
    const QStringList failures = toggleEveryRow(
        tree.model(), [&] { return Scene3D::of(*h.globe); }, differs3D, true,
        kRowsOut + QStringLiteral("/row-toggles-3d.txt"));
    QVERIFY2(failures.isEmpty(), qPrintable(failures.join(QLatin1Char('\n'))));
}

void TestGlobeMeshView::nothingDrawsWithoutARow()
{
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.addMeshLayer());
    QVERIFY(h.waitForMesh());
    QVERIFY(h.waitForWater());
    QVERIFY(h.showTime(kWetTime));
    LayerTreePanel tree;
    tree.setCanvas(h.canvas);
    LayerTreeModel *m = tree.model();
    // Every row of the results unchecked and the mesh layer hidden: the results layer is shown
    // and nothing of it is.
    const QModelIndex layerIdx = m->indexForLayer(h.results);
    QVERIFY(layerIdx.isValid());
    std::vector<QPersistentModelIndex> rows;
    for (int r = 0; r < m->rowCount(layerIdx); ++r) {
        const QModelIndex row = m->index(r, 0, layerIdx);
        if (m->isSublayerGroupIndex(row)) {
            for (int c = 0; c < m->rowCount(row); ++c)
                rows.emplace_back(m->index(c, 0, row));
        } else {
            rows.emplace_back(row);
        }
    }
    QVERIFY(!rows.empty());
    for (const QPersistentModelIndex &row : rows)
        m->setData(row, Qt::Unchecked, Qt::CheckStateRole);
    h.meshLayer->setVisible(false);
    QVERIFY(h.results->isVisible());
    QTest::qWait(300);

    // 3D: no cell drawn, no edge, no water.
    const auto drawnCells = [&] {
        const auto colors = h.globe->sceneItem()->meshColors();
        int n = 0;
        for (std::size_t c = 0; colors && c < colors->colors.size(); ++c)
            n += (colors->colors[c] >> 24) != 0 ? 1 : 0;
        return n;
    };
    const auto edges = [&] {
        const auto colors = h.globe->sceneItem()->meshColors();
        return colors && colors->edgeWidth > 0.0 && colors->edgeColor.isValid() &&
               colors->edgeColor.alpha() > 0;
    };
    (void)QTest::qWaitFor([&] { return drawnCells() == 0 && !edges(); }, 3000);
    QVERIFY2(drawnCells() == 0,
             qPrintable(QStringLiteral("3D draws %1 cells with every row off").arg(drawnCells())));
    QVERIFY2(!edges(), "3D draws mesh edges with every row off");
    QVERIFY2(!h.globe->sceneItem()->water(), "3D draws water with every row off");
    QVERIFY2(!h.globe->meshVertices() || h.globe->meshVertices()->count == 0,
             "3D draws mesh vertices with every row off");
    QVERIFY2(!h.globe->meshStreaks(), "3D draws flow streaks with every row off");

    // 2D: the results renderer draws nothing.
    h.window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Canvas2D);
    QTest::qWait(100);
    Map2D map;
    map.attach(h);
    map.draw();
    QTest::qWait(300);
    map.draw();
    QCOMPARE(drawnVertices(map.resultsRoot), 0);
}

void TestGlobeMeshView::onGroundMeshDrawsAsGeometry()
{
    // Owner 2026-12-10 ("rendered as an image, a tiled one, blurry edges"): on the ground
    // (Draped; a document's first terrain chooses it) the cells are drawn in 3D as at the bed, their vertices
    // on the displayed terrain and without a skirt; nothing of the mesh is painted into the
    // imagery.
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    QVERIFY(h.showTime(kWetTime));
    TerrainDisplayModel *display = h.window->terrainDisplay();
    display->setMeshPlacement(MeshPlacement::AtBed);
    QTRY_VERIFY(!h.globe->heightField().meshOnGround());
    QTRY_VERIFY(h.globe->mesh() && !h.globe->mesh()->onGround);
    QTRY_VERIFY(h.globe->sceneItem()->mesh() == h.globe->mesh());
    QVERIFY2(!h.globe->mesh()->skirt.empty(), "no skirt at the bed");
    QTest::qWait(200); // the imagery sync
    const int drawn = drawnImageryLayers(*h.globe);

    display->setMeshPlacement(MeshPlacement::Draped);
    QTRY_VERIFY(h.globe->heightField().meshOnGround());
    QTRY_VERIFY2(h.globe->mesh() && h.globe->mesh()->onGround, "the snapshot is not on the ground");
    QTest::qWait(200);
    QVERIFY2(h.globe->sceneItem()->mesh() == h.globe->mesh(),
             "the cells are not drawn in 3D on the ground");
    QVERIFY2(h.globe->mesh()->skirt.empty(), "a skirt on the ground");
    QCOMPARE(drawnImageryLayers(*h.globe), drawn); // nothing of the mesh painted into the imagery

    // The document's first terrain, a flat one, becomes its ground and takes the mesh on it.
    display->setMeshPlacement(MeshPlacement::AtBed);
    QTRY_VERIFY(!h.globe->heightField().meshOnGround());
    QTRY_VERIFY(h.globe->mesh() && !h.globe->mesh()->onGround);
    const QString dem = writeFlatDem(*h.globe, h.centerOf(kCells / 2),
                                     QStringLiteral("geometry-flat-50m.tif"), 50.0);
    QVERIFY(!dem.isEmpty());
    TerrainSource source;
    source.path = dem;
    source.name = QStringLiteral("flat");
    display->setSource(source);
    QVERIFY2(QTest::qWaitFor([&] { return h.globe->terrain()->probe().ok; }, 10000), "no probe");
    QTRY_VERIFY(h.globe->heightField().meshOnGround());
    QTRY_VERIFY2(h.globe->mesh() && h.globe->mesh()->onGround,
                 "the snapshot is not on the terrain");
    QTest::qWait(200);
    QVERIFY2(h.globe->sceneItem()->mesh() == h.globe->mesh(),
             "the cells are not drawn in 3D on the terrain");
    QVERIFY2(h.globe->mesh()->skirt.empty(), "a skirt on the terrain");
    QCOMPARE(drawnImageryLayers(*h.globe), drawn);
}

void TestGlobeMeshView::terrainRefinementMovesTheMesh()
{
    // Owner 2026-12-10: terrain tiles landing under the mesh re-place its vertices (a new
    // geometry snapshot) and move the vertex markers and the selection with them; the cells are
    // the same, so the colors are not rebuilt (nothing recolors, nothing is re-uploaded).
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    QVERIFY(h.showTime(kWetTime));
    OpenSWMM::Render::MeshNodeSublayer *row = h.results->meshNodeSublayer();
    QVERIFY(row);
    row->setVisible(true);
    QTRY_VERIFY2(h.globe->meshVertices(), "no vertex markers");
    TerrainDisplayModel *display = h.window->terrainDisplay();
    QVERIFY(display->meshPlacement() == MeshPlacement::AtBed); // no terrain yet
    const int a = h.wetCellFrom(0);
    QVERIFY(a >= 0);
    h.results->highlightCells({a});
    QTRY_VERIFY(h.globe->meshSelection() && h.globe->meshSelection()->selectedCount == 1);
    QTest::qWait(300);
    const auto before = h.globe->mesh();
    const auto colors = h.globe->meshColors();
    const auto vertices = h.globe->meshVertices();
    const auto selection = h.globe->meshSelection();
    QVERIFY(before && colors && vertices && selection);
    QVERIFY(!before->onGround);
    const quint64 builds = h.globe->meshColorBuilds();

    // A terrain arrives under the mesh: its tiles land and the mesh is re-placed on them.
    const QString dem = writeFlatDem(*h.globe, h.centerOf(kCells / 2),
                                     QStringLiteral("refinement-flat-50m.tif"), 50.0);
    QVERIFY(!dem.isEmpty());
    TerrainSource source;
    source.path = dem;
    source.name = QStringLiteral("flat");
    display->setSource(source);
    QVERIFY2(QTest::qWaitFor([&] { return h.globe->terrain()->probe().ok; }, 10000), "no probe");
    QTRY_VERIFY2(h.globe->mesh() && h.globe->mesh() != before && h.globe->mesh()->onGround,
                 "the mesh was not re-placed on the terrain");
    QTest::qWait(500); // the later tiles
    QCOMPARE(h.globe->sceneItem()->mesh(), h.globe->mesh());
    QVERIFY2(h.globe->meshColorBuilds() == builds,
             qPrintable(QStringLiteral("the terrain re-placement rebuilt the colors %1 times")
                            .arg(h.globe->meshColorBuilds() - builds)));
    QCOMPARE(h.globe->meshColors(), colors);
    QVERIFY2(h.globe->meshVertices() && h.globe->meshVertices() != vertices,
             "the vertex markers did not move with the mesh");
    QVERIFY2(h.globe->meshSelection() && h.globe->meshSelection() != selection &&
                 h.globe->meshSelection()->selectedCount == 1,
             "the selection did not follow the mesh");
    // A step still recolors.
    const int to = h.results->currentTimeIndex() == 0 ? 1 : 0;
    h.results->setCurrentTimeIndex(to);
    QTRY_VERIFY(h.globe->meshColors() && h.globe->meshColors()->time == to);
    QVERIFY(h.globe->meshColorBuilds() > builds);
}

void TestGlobeMeshView::anOpacityChangeKeepsTheGeometry()
{
    // Scalability S1 (2026-12-10): a layer's opacity is no part of the mesh's geometry (owner
    // 2026-12-12: it scales the colors, as in 2D), and neither is the layers' order: a change of
    // either keeps the snapshot and builds none (a full build is 3 s at 6M cells).
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    QTest::qWait(300);
    QVERIFY(h.showTime(kWetTime)); // wet cells: the layer's own display, a per-pixel field here
    const auto before = h.globe->mesh();
    QVERIFY(before);
    const quint64 builds = h.globe->meshGeometryBuilds();
    const auto whole = h.globe->meshColors();
    const auto wholeFields = h.globe->meshFields();
    QVERIFY(whole && wholeFields && !wholeFields->layers.empty());
    // Every alpha a field carries, in one order: its corners' (Colors), its levels' (Bands,
    // Isolines) and the color under its lower limit.
    const auto alphas = [](const MeshFieldsSnapshot &fields) {
        std::vector<int> out;
        for (const MeshFieldLayer &layer : fields.layers) {
            for (const std::array<QRgb, 3> &corners : layer.colors)
                for (QRgb rgb : corners)
                    out.push_back(qAlpha(rgb));
            for (QRgb rgb : layer.levelColors)
                out.push_back(qAlpha(rgb));
            out.push_back(qAlpha(layer.belowColor));
        }
        return out;
    };
    const std::vector<int> wholeAlphas = alphas(*wholeFields);
    QVERIFY2(std::any_of(wholeAlphas.cbegin(), wholeAlphas.cend(), [](int a) { return a != 0; }),
             "no field color is painted at a wet step");
    const quint64 wholeBuilds = h.globe->meshColorBuilds();
    h.results->setOpacity(0.5);
    QTest::qWait(300);
    QCOMPARE(h.globe->mesh(), before);
    QVERIFY2(h.globe->meshGeometryBuilds() == builds,
             qPrintable(QStringLiteral("the opacity change built the geometry %1 times")
                            .arg(h.globe->meshGeometryBuilds() - builds)));
    // The colors and fields are rebuilt, every alpha halved (the cells' and the field corners').
    QVERIFY2(QTest::qWaitFor([&] { return h.globe->meshColorBuilds() > wholeBuilds; }, 5000),
             "the opacity change left the colors");
    const auto half = h.globe->meshColors();
    QVERIFY(half && half->cellCount == whole->cellCount);
    for (quint32 c = 0; c < half->cellCount; ++c) {
        const int was = int(whole->colors[c] >> 24);
        const int now = int(half->colors[c] >> 24);
        QVERIFY2(std::abs(now - std::lround(0.5 * was)) <= 1,
                 qPrintable(
                     QStringLiteral("cell %1: alpha %2 at 0.5, %3 at 1").arg(c).arg(now).arg(was)));
    }
    const auto halfFields = h.globe->meshFields();
    QVERIFY(halfFields && halfFields->layers.size() == wholeFields->layers.size());
    const std::vector<int> halfAlphas = alphas(*halfFields);
    QCOMPARE(halfAlphas.size(), wholeAlphas.size());
    for (std::size_t i = 0; i < halfAlphas.size(); ++i)
        QVERIFY2(std::abs(halfAlphas[i] - std::lround(0.5 * wholeAlphas[i])) <= 1,
                 qPrintable(QStringLiteral("field color %1: alpha %2 at 0.5, %3 at 1")
                                .arg(i)
                                .arg(halfAlphas[i])
                                .arg(wholeAlphas[i])));
    // The order may change the rows under the results: the colors are rebuilt, at once.
    const quint64 colorBuilds = h.globe->meshColorBuilds();
    emit h.canvas->layerOrderChanged();
    QTest::qWait(300);
    QVERIFY2(h.globe->meshColorBuilds() > colorBuilds, "the order change left the colors");
    QCOMPARE(h.globe->mesh(), before);
    QVERIFY2(h.globe->meshGeometryBuilds() == builds,
             qPrintable(QStringLiteral("the layer order change built the geometry %1 times")
                            .arg(h.globe->meshGeometryBuilds() - builds)));
    // Faded out, the layer is not drawn; back, its geometry is the one it had.
    h.results->setOpacity(0.0);
    QVERIFY2(QTest::qWaitFor([&] { return !h.globe->mesh(); }, 5000), "the mesh stayed");
    h.results->setOpacity(1.0);
    QVERIFY2(h.waitForMesh(), "the mesh did not come back");
    QCOMPARE(h.globe->mesh(), before);
    QCOMPARE(h.globe->meshGeometryBuilds(), builds);
}

void TestGlobeMeshView::hidingAndShowingKeepsTheGeometry()
{
    // Scalability S1 (2026-12-10): a layer hidden keeps its geometry for its return: shown
    // again under the same placement it is the same snapshot (the pass keeps its buffer), with
    // its colors rebuilt. A step while hidden does not cost the geometry either.
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    QTest::qWait(300);
    const auto before = h.globe->mesh();
    QVERIFY(before);
    const quint64 builds = h.globe->meshGeometryBuilds();
    h.results->setVisible(false);
    QVERIFY2(QTest::qWaitFor([&] { return !h.globe->mesh(); }, 5000), "the mesh stayed");
    QVERIFY(!h.globe->sceneItem()->mesh());
    h.results->setCurrentTimeIndex(h.results->currentTimeIndex() == 0 ? 1 : 0);
    QTest::qWait(200);
    h.results->setVisible(true);
    QVERIFY2(h.waitForMesh(), "the mesh did not come back");
    QCOMPARE(h.globe->mesh(), before);
    QCOMPARE(h.globe->sceneItem()->mesh(), before);
    QVERIFY2(h.globe->meshGeometryBuilds() == builds,
             qPrintable(QStringLiteral("hiding and showing built the geometry %1 times")
                            .arg(h.globe->meshGeometryBuilds() - builds)));
    QVERIFY(h.globe->meshColors() && h.globe->meshColors()->time == h.results->currentTimeIndex());
    // A change of the placement while hidden is not missed: the geometry is built for it.
    h.results->setVisible(false);
    QVERIFY2(QTest::qWaitFor([&] { return !h.globe->mesh(); }, 5000), "the mesh stayed");
    h.window->terrainDisplay()->setExaggeration(h.window->terrainDisplay()->display().exaggeration +
                                                1.0);
    QTest::qWait(200);
    h.results->setVisible(true);
    QVERIFY2(h.waitForMesh(), "the mesh did not come back");
    QVERIFY2(h.globe->mesh() != before, "the exaggeration changed and the old geometry returned");
    QVERIFY(h.globe->meshGeometryBuilds() > builds);
}

void TestGlobeMeshView::aBurstOfTilesRebuildsOnlyTheBands()
{
    // Scalability S1 (2026-12-10): terrain tiles landing under the mesh one after another (a
    // camera move, the terrain loading) re-place the mesh once, after the last (kDrapeSettleMs
    // of quiet), not once per 150 ms of the burst. S2 (B3, 2026-12-11): the geometry on the
    // ground carries no vertices the tiles would place, so the burst builds no geometry and no
    // locator at all: the leaves' height bands alone, once. Four batches 60 ms apart, each a zoom
    // level's tiles over the mesh, are one bands build. Tiles landing while the layer is hidden
    // are no part of its kept geometry either: shown again, it is the same snapshot.
    constexpr double kGround = 50.0;
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    const GeoFrame &frame = *h.globe->frame();
    const QString dem = writeFlatDem(*h.globe, h.centerOf(kCells / 2),
                                     QStringLiteral("burst-flat-50m.tif"), kGround);
    QVERIFY(!dem.isEmpty());
    TerrainSource source;
    source.path = dem;
    source.name = QStringLiteral("flat");
    h.window->terrainDisplay()->setSource(source);
    TerrainTileSource *terrain = h.globe->terrain();
    QVERIFY(terrain);
    QVERIFY2(QTest::qWaitFor([&] { return terrain->probe().ok; }, 10000), "no probe");
    QTRY_VERIFY2(h.globe->mesh() && h.globe->mesh()->onGround, "the mesh is not on the ground");
    QTest::qWait(600); // the probe's and the first tiles' re-placements
    std::vector<std::pair<double, double>> lonLat;
    for (const QPointF &p : h.results->m_sceneVerts) {
        double lon = 0.0;
        double lat = 0.0;
        QVERIFY(frame.canvasToGeodetic(p.x(), -p.y(), lon, lat));
        lonLat.emplace_back(lon, lat);
    }
    const int zoom = terrain->maxDataZoom();
    QVERIFY2(zoom >= 5, "the burst needs five zoom levels");
    // Levels not cached yet, the deepest kept for the hidden phase: each batch stores new tiles
    // under the mesh.
    const auto uncached = [&](int z) {
        QSet<TileId> tiles;
        for (const auto &[lon, lat] : lonLat) {
            const TileId tile = TilePyramid::tileAt(lon, lat, z);
            if (!terrain->heightTile(tile, false))
                tiles.insert(tile);
        }
        return tiles;
    };
    std::vector<QSet<TileId>> batches;
    for (int z = zoom - 4; z < zoom; ++z) {
        const QSet<TileId> tiles = uncached(z);
        if (!tiles.isEmpty())
            batches.push_back(tiles);
    }
    QVERIFY2(batches.size() >= 3,
             qPrintable(QStringLiteral("only %1 zoom levels were not cached").arg(batches.size())));
    const auto landed = [&](const std::vector<QSet<TileId>> &sets) {
        return QTest::qWaitFor(
            [&] {
                for (const QSet<TileId> &tiles : sets)
                    for (const TileId &tile : tiles)
                        if (!terrain->heightTile(tile, false))
                            return false;
                return true;
            },
            10000);
    };
    QTRY_VERIFY2(h.globe->meshLocator() && h.globe->meshLocatorBands(), "no locator");
    const auto before = h.globe->mesh();
    QVERIFY2(before->chunks.empty(), "the geometry on the terrain still carries triangles");
    const auto locator = h.globe->meshLocator();
    const auto bands = h.globe->meshLocatorBands();
    const quint64 builds = h.globe->meshGeometryBuilds();
    const quint64 locatorBuilds = h.globe->meshLocatorBuilds();
    const quint64 bandsBuilds = h.globe->meshBandsBuilds();
    const quint64 revision = terrain->drapeRevision();
    for (const QSet<TileId> &tiles : batches) {
        for (const TileId &tile : tiles)
            terrain->heightTile(tile, true);
        terrain->endFrame();
        QTest::qWait(60);
    }
    QVERIFY2(landed(batches), "the tiles over the mesh never came");
    QVERIFY(terrain->drapeRevision() > revision);
    QTest::qWait(600);
    QVERIFY2(h.globe->meshGeometryBuilds() == builds,
             qPrintable(QStringLiteral("the burst built the geometry %1 times, not 0")
                            .arg(h.globe->meshGeometryBuilds() - builds)));
    QCOMPARE(h.globe->mesh(), before);
    QVERIFY2(h.globe->meshLocatorBuilds() == locatorBuilds,
             qPrintable(QStringLiteral("the burst built the locator %1 times")
                            .arg(h.globe->meshLocatorBuilds() - locatorBuilds)));
    QCOMPARE(h.globe->meshLocator(), locator);
    QVERIFY2(h.globe->meshBandsBuilds() - bandsBuilds == 1,
             qPrintable(QStringLiteral("the burst built the bands %1 times, not once")
                            .arg(h.globe->meshBandsBuilds() - bandsBuilds)));
    QVERIFY2(h.globe->meshLocatorBands() != bands, "the bands were not rebuilt");
    QVERIFY(h.globe->sceneItem()->meshLocatorBands() == h.globe->meshLocatorBands());
    QVERIFY(h.globe->mesh()->onGround);

    // Hidden, the layer keeps its geometry (S1); the deepest level's tiles land meanwhile.
    // Shown again, the geometry is the one it had (the tiles are no part of it), its bands new.
    const QSet<TileId> deepest = uncached(zoom);
    QVERIFY2(!deepest.isEmpty(), "the deepest zoom level is cached already");
    const auto bandsAfterBurst = h.globe->meshLocatorBands();
    h.results->setVisible(false);
    QVERIFY2(QTest::qWaitFor([&] { return !h.globe->mesh(); }, 5000), "the mesh stayed");
    for (const TileId &tile : deepest)
        terrain->heightTile(tile, true);
    terrain->endFrame();
    QVERIFY2(landed({deepest}), "the deepest tiles never came");
    QTest::qWait(600);
    h.results->setVisible(true);
    // One pass at a time: the pass that brings the mesh back starts the bands' build for the
    // tiles that landed meanwhile (the worker's; a later pass brings its result).
    QVERIFY2(passesUntil([&] { return h.globe->mesh() != nullptr; }, 10000),
             "the mesh did not come back");
    QCOMPARE(h.globe->mesh(), before);
    QVERIFY2(h.globe->meshBandsPending() || h.globe->meshLocatorBands() != bandsAfterBurst,
             "no bands build for the tiles that landed while hidden");
    QVERIFY2(h.globe->meshGeometryBuilds() == builds,
             qPrintable(QStringLiteral("tiles landing while hidden built the geometry %1 times")
                            .arg(h.globe->meshGeometryBuilds() - builds)));
    QTRY_VERIFY2(h.globe->meshLocatorBands() && h.globe->meshLocatorBands() != bandsAfterBurst,
                 "the bands were not rebuilt for the tiles that landed while hidden");
    QTRY_VERIFY2(bandsHold(*h.globe, kGround), "the layer shown again is off the terrain");
    QCOMPARE(h.globe->meshLocator(), locator);
}

void TestGlobeMeshView::theLocatorBuildsOffTheGuiThread()
{
    // S2 (B3): the locator of a mesh on the ground is built on a worker (seconds at millions of
    // cells; S5, 2026-12-12: in the bare geometry's job, beside it); the result is adopted when
    // it comes, built off the GUI thread. A result for a layer no longer shown is dropped:
    // hidden before the worker is done, the layer keeps the locator it had; shown again, a new
    // build serves it.
    constexpr double kGround = 50.0;
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    TerrainDisplayModel *display = h.window->terrainDisplay();
    // A terrain: the document's first puts the mesh on the ground with the locator's geometry.
    const QString dem = writeFlatDem(*h.globe, h.centerOf(kCells / 2),
                                     QStringLiteral("worker-flat-50m.tif"), kGround);
    QVERIFY(!dem.isEmpty());
    TerrainSource source;
    source.path = dem;
    source.name = QStringLiteral("flat");
    display->setSource(source);
    QVERIFY2(QTest::qWaitFor([&] { return h.globe->terrain()->probe().ok; }, 10000), "no probe");
    QTRY_VERIFY2(h.globe->mesh() && h.globe->mesh()->onGround, "the mesh is not on the terrain");
    QTRY_VERIFY2(h.globe->meshLocator(), "no locator on the terrain");
    QVERIFY2(h.globe->meshLocatorBuiltOffGuiThread(), "the locator was built on the GUI thread");
    QVERIFY(!h.globe->meshLocatorPending());
    QTest::qWait(600); // the first tiles' bands

    // At the bed and back on the ground (S4: the same locator, its tables never read the
    // placement; at the bed the bands are the bed's own): no build.
    const auto onTheGround = h.globe->meshLocator();
    const quint64 builds = h.globe->meshLocatorBuilds();
    display->setMeshPlacement(MeshPlacement::AtBed);
    QTRY_VERIFY(h.globe->mesh() && !h.globe->mesh()->onGround);
    QTest::qWait(100);
    QVERIFY2(h.globe->meshLocator() == onTheGround && !h.globe->meshLocatorPending(),
             "the placement rebuilt the locator");
    display->setMeshPlacement(MeshPlacement::Draped);
    QTRY_VERIFY(h.globe->mesh() && h.globe->mesh()->onGround);
    QTest::qWait(100);
    QVERIFY2(h.globe->meshLocator() == onTheGround && h.globe->meshLocatorBuilds() == builds,
             "the placement rebuilt the locator");
    // A new relief: a new build. S5 (2026-12-12): in the geometry's job (the bare geometry's
    // worker build, S5b), started beside the geometry.
    display->setExaggeration(display->exaggeration() + 1.0);
    QTRY_VERIFY2(h.globe->meshLocator() && h.globe->meshLocator() != onTheGround,
                 "no locator for the new relief");
    QVERIFY2(h.globe->meshLocatorCameWithGeometry(), "the locator was built after its geometry");
    QVERIFY2(h.globe->meshLocatorBuiltOffGuiThread(), "the locator was built on the GUI thread");
    QVERIFY(!h.globe->meshLocatorPending());
    QVERIFY(h.globe->mesh() && h.globe->mesh()->onGround);
    QCOMPARE(h.globe->meshLocatorBuilds(), builds + 1);
    const auto newRelief = h.globe->meshLocator();
    {
        // Hidden before the next relief's result comes (the pool held: its job waits queued):
        // the result is dropped, nothing adopted for a hidden layer (it keeps the locator of the
        // geometry it keeps).
        PoolHold pool;
        QVERIFY2(pool.hold(), "the pool's threads were not all held");
        display->setExaggeration(display->exaggeration() + 1.0);
        QTRY_VERIFY2(h.globe->meshLocatorBuilds() == builds + 2, "no build started");
        h.results->setVisible(false);
        QVERIFY2(QTest::qWaitFor([&] { return !h.globe->mesh(); }, 5000), "the mesh stayed");
    }
    QTest::qWait(200);
    QVERIFY2(h.globe->meshLocator() == newRelief, "a locator was adopted for a hidden layer");
    QVERIFY(!h.globe->sceneItem()->meshLocator());
    // Shown again: a build for it, adopted, off the GUI thread.
    h.results->setVisible(true);
    QVERIFY2(h.waitForMesh(), "the mesh did not come back");
    QTRY_VERIFY2(h.globe->meshLocator() && h.globe->meshLocator() != newRelief,
                 "no locator back on the terrain");
    QVERIFY(h.globe->meshLocatorBuiltOffGuiThread());
    QVERIFY(!h.globe->meshLocatorPending());
    QCOMPARE(h.globe->meshLocatorBuilds(), builds + 3);
    QTRY_VERIFY(h.globe->sceneItem()->meshLocator() == h.globe->meshLocator());
    QVERIFY(h.globe->meshLocatorBands() &&
            h.globe->sceneItem()->meshLocatorBands() == h.globe->meshLocatorBands());
}

void TestGlobeMeshView::theBandsBuildOffTheGuiThread()
{
    // S2 Slice C (2026-12-11): under a terrain the leaves' bands read the cached tiles (385 ms at
    // 6M cells with every tile under the mesh cached at a lidar DEM's zoom): they are built off
    // the GUI thread, first in the locator's job (S5, 2026-12-12: the bare geometry's), then one
    // build at a time per burst of tiles, a request during a build kept for one more after it
    // (the tiles it brought). The view says a build is pending in between; the item takes each
    // result.
    constexpr double kGround = 50.0;
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    // S4: the mesh at its bed has its own locator; the terrain's must replace it.
    QTRY_VERIFY2(h.globe->meshLocator(), "no locator at the bed");
    const auto atBed = h.globe->meshLocator();
    const GeoFrame &frame = *h.globe->frame();
    const QString dem = writeFlatDem(*h.globe, h.centerOf(kCells / 2),
                                     QStringLiteral("bands-worker-flat-50m.tif"), kGround);
    QVERIFY(!dem.isEmpty());
    TerrainSource source;
    source.path = dem;
    source.name = QStringLiteral("flat");
    h.window->terrainDisplay()->setSource(source);
    TerrainTileSource *terrain = h.globe->terrain();
    QVERIFY(terrain);
    // One event-loop pass at a time, so what the locator's adoption pass leaves is seen before
    // the next: the locator comes with its bands, both the worker's (one build, counted when its
    // job started), and the adoption asks for fresh ones (tiles may have landed under the job).
    const quint64 locatorBuilds = h.globe->meshLocatorBuilds();
    quint64 bandsAtJobStart = 0;
    bool jobSeen = false;
    QVERIFY2(passesUntil(
                 [&] {
                     if (!jobSeen && h.globe->meshLocatorBuilds() > locatorBuilds) {
                         jobSeen = true;
                         bandsAtJobStart = h.globe->meshBandsBuilds();
                     }
                     return h.globe->meshLocator() != nullptr && h.globe->meshLocator() != atBed;
                 },
                 15000),
             "no locator on the terrain");
    QVERIFY2(jobSeen, "the locator's job was never seen before its adoption");
    QVERIFY2(h.globe->meshLocatorCameWithGeometry(), "the locator was built after its geometry");
    QVERIFY(h.globe->mesh() && h.globe->mesh()->onGround);
    QVERIFY2(h.globe->meshLocatorBands(), "the locator came without its bands");
    QVERIFY2(h.globe->meshBandsBuiltOffGuiThread(), "the first bands were built on the GUI thread");
    QVERIFY2(h.globe->meshLocatorCameWithBands(), "the bands were built apart from the locator");
    // At least one more: a tile burst landing under the job starts a build too, and a flat DEM's
    // build can finish within the pass that started it, so a kept request runs in that pass.
    QVERIFY2(h.globe->meshBandsBuilds() >= bandsAtJobStart + 1,
             "the adoption did not ask for fresh bands");
    QTRY_VERIFY2(bandsHold(*h.globe, kGround), "the bands do not hold the terrain");
    QTest::qWait(600); // the first tiles' bands
    QTRY_VERIFY(!h.globe->meshBandsPending());
    QVERIFY(h.globe->sceneItem()->meshLocatorBands() == h.globe->meshLocatorBands());

    // A rebuild asked for (a burst settled): pending until the worker's result lands; one asked
    // for meanwhile is kept, and runs once after it.
    const auto before = h.globe->meshLocatorBands();
    const quint64 builds = h.globe->meshBandsBuilds();
    QVERIFY(QMetaObject::invokeMethod(h.globe, "invalidateMeshBands"));
    QVERIFY2(h.globe->meshBandsPending(), "the bands were built in place, on the GUI thread");
    QCOMPARE(h.globe->meshLocatorBands(), before); // the result needs an event-loop pass
    QCOMPARE(h.globe->meshBandsBuilds(), builds + 1);
    QVERIFY(QMetaObject::invokeMethod(h.globe, "invalidateMeshBands"));
    QCOMPARE(h.globe->meshBandsBuilds(), builds + 1); // kept, not started
    QTRY_COMPARE(h.globe->meshBandsBuilds(), builds + 2);
    QTRY_VERIFY(!h.globe->meshBandsPending());
    QVERIFY2(h.globe->meshLocatorBands() != before, "the bands were not rebuilt");
    QVERIFY2(h.globe->meshBandsBuiltOffGuiThread(), "the rebuilt bands came from the GUI thread");
    QVERIFY(h.globe->sceneItem()->meshLocatorBands() == h.globe->meshLocatorBands());
    QVERIFY(bandsHold(*h.globe, kGround));
    QCOMPARE(h.globe->meshLocatorBands()->terrainRevision, terrain->revision());

    // A real burst: a zoom level's tiles over the mesh, not cached yet, land; the bands follow.
    std::vector<std::pair<double, double>> lonLat;
    for (const QPointF &p : h.results->m_sceneVerts) {
        double lon = 0.0;
        double lat = 0.0;
        QVERIFY(frame.canvasToGeodetic(p.x(), -p.y(), lon, lat));
        lonLat.emplace_back(lon, lat);
    }
    QSet<TileId> tiles;
    for (int z = terrain->maxDataZoom(); z >= 0 && tiles.isEmpty(); --z)
        for (const auto &[lon, lat] : lonLat) {
            const TileId tile = TilePyramid::tileAt(lon, lat, z);
            if (!terrain->heightTile(tile, false))
                tiles.insert(tile);
        }
    QVERIFY2(!tiles.isEmpty(), "every zoom level over the mesh is cached already");
    const auto asked = h.globe->meshLocatorBands();
    for (const TileId &tile : tiles)
        terrain->heightTile(tile, true);
    terrain->endFrame();
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     for (const TileId &tile : tiles)
                         if (!terrain->heightTile(tile, false))
                             return false;
                     return true;
                 },
                 10000),
             "the tiles over the mesh never came");
    QTRY_VERIFY2(h.globe->meshLocatorBands() != asked, "the burst did not rebuild the bands");
    QTRY_VERIFY(!h.globe->meshBandsPending());
    QVERIFY2(h.globe->meshBandsBuiltOffGuiThread(), "the burst's bands came from the GUI thread");
    QVERIFY(h.globe->sceneItem()->meshLocatorBands() == h.globe->meshLocatorBands());
    QVERIFY(bandsHold(*h.globe, kGround));
}

void TestGlobeMeshView::theViewKeepsASlimLocatorOnceItIsUp()
{
    // C-6 M2 (2026-12-25): the 3D view held the locator's tables after the GPU had them (0.95 GB
    // at 10M quads; on Apple silicon the GPU's copy is in the same memory). Once the scene item
    // reports a revision whole on the GPU, the view keeps a slim copy of it (no tables) and
    // every copy of the whole one goes. A report that the pass holds that slim copy without its
    // tables (a device reset) brings the whole locator back: one build. Offscreen views render
    // no frames: the item's seam stands for a frame's report.
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    QVERIFY2(passesUntil([&] { return h.globe->meshLocator() != nullptr; }, 10000), "no locator");
    std::weak_ptr<const MeshLocatorSnapshot> whole = h.globe->meshLocator();
    const quint64 revision = h.globe->meshLocator()->revision;
    const quint64 builds = h.globe->meshLocatorBuilds();
    QVERIFY(!h.globe->meshLocator()->slim);
    GlobeSceneItem *item = h.globe->sceneItem();

    // A report of another revision: nothing changes.
    GlobeSceneItem::Uploads stale;
    stale.locatorWhole = revision + 1;
    stale.locatorHeld = revision + 1;
    item->reportUploadsForTests(stale);
    QTest::qWait(50);
    QVERIFY2(!h.globe->meshLocator()->slim, "a report of another revision slimmed the locator");

    // Whole on the GPU: a slim copy of the same revision, the item's too; the whole one is gone.
    GlobeSceneItem::Uploads up;
    up.locatorWhole = revision;
    up.locatorHeld = revision;
    item->reportUploadsForTests(up);
    QTRY_VERIFY2(h.globe->meshLocator() && h.globe->meshLocator()->slim,
                 "the view kept the whole locator");
    QCOMPARE(h.globe->meshLocator()->revision, revision);
    QVERIFY(item->meshLocator() == h.globe->meshLocator());
    QVERIFY2(whole.expired(), "a copy of the whole locator is still held");
    QCOMPARE(h.globe->meshLocatorBuilds(), builds);

    // A reset report of another revision: the slim copy stays.
    GlobeSceneItem::Uploads other;
    other.locatorHeld = revision + 1;
    other.locatorWantsFull = true;
    item->reportUploadsForTests(other);
    QTest::qWait(50);
    QVERIFY2(h.globe->meshLocator() && h.globe->meshLocator()->slim,
             "a reset report of another revision dropped the slim locator");
    QCOMPARE(h.globe->meshLocatorBuilds(), builds);

    // The pass lost its tables (a device reset): the whole locator comes back, one build.
    GlobeSceneItem::Uploads lost;
    lost.locatorHeld = revision;
    lost.locatorWantsFull = true;
    item->reportUploadsForTests(lost);
    QTRY_VERIFY2(h.globe->meshLocator() && !h.globe->meshLocator()->slim,
                 "the whole locator did not come back");
    QCOMPARE(h.globe->meshLocatorBuilds(), builds + 1);
    QVERIFY(h.globe->meshLocator()->revision != revision);
    QTRY_VERIFY(item->meshLocator() == h.globe->meshLocator());
}

void TestGlobeMeshView::theViewKeepsASlimWaterOnceItIsUp()
{
    // C-6 M2 (2026-12-25): the 3D view held the water's vertices after the GPU had them (0.93 GB
    // at 10M quads; on Apple silicon the GPU's copy is in the same memory). Once the scene item
    // reports a revision whole on the GPU, the view keeps a slim copy of it (no vertices) and
    // every copy of the whole one goes. A report that the pass holds that slim copy without its
    // vertices (a device reset) brings the whole water back: one build, on a worker. Offscreen
    // views render no frames: the item's seam stands for a frame's report.
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    QVERIFY2(h.waitForWater(), "the view published no water");
    QTRY_VERIFY(!h.globe->waterPending());
    std::weak_ptr<const WaterSnapshot> whole = h.globe->water();
    const quint64 revision = h.globe->water()->revision;
    const quint64 jobBuilds = h.globe->waterJobBuilds();
    const quint64 guiBuilds = h.globe->waterGuiBuilds();
    QVERIFY(!h.globe->water()->slim);
    GlobeSceneItem *item = h.globe->sceneItem();

    // A report of another revision: nothing changes.
    GlobeSceneItem::Uploads stale;
    stale.waterWhole = revision + 1;
    stale.waterHeld = revision + 1;
    item->reportUploadsForTests(stale);
    QTest::qWait(50);
    QVERIFY2(!h.globe->water()->slim, "a report of another revision slimmed the water");

    // Whole on the GPU: a slim copy of the same revision, the item's too; the whole one is gone.
    GlobeSceneItem::Uploads up;
    up.waterWhole = revision;
    up.waterHeld = revision;
    item->reportUploadsForTests(up);
    QTRY_VERIFY2(h.globe->water() && h.globe->water()->slim, "the view kept the whole water");
    QCOMPARE(h.globe->water()->revision, revision);
    QVERIFY(item->water() == h.globe->water());
    QVERIFY2(whole.expired(), "a copy of the whole water is still held");

    // A reset report of another revision: the slim copy stays.
    GlobeSceneItem::Uploads other;
    other.waterHeld = revision + 1;
    other.waterWantsFull = true;
    item->reportUploadsForTests(other);
    QTest::qWait(50);
    QVERIFY2(h.globe->water() && h.globe->water()->slim,
             "a reset report of another revision dropped the slim water");
    QCOMPARE(h.globe->waterJobBuilds(), jobBuilds);

    // The pass lost its vertices (a device reset): the whole water comes back from one build on
    // a worker; reported again while it builds, no second one starts.
    GlobeSceneItem::Uploads lost;
    lost.waterHeld = revision;
    lost.waterWantsFull = true;
    item->reportUploadsForTests(lost);
    item->reportUploadsForTests(lost);
    QTRY_VERIFY2(h.globe->water() && !h.globe->water()->slim, "the whole water did not come back");
    QCOMPARE(h.globe->waterJobBuilds(), jobBuilds + 1);
    QCOMPARE(h.globe->waterGuiBuilds(), guiBuilds);
    QVERIFY(h.globe->water()->revision != revision);
    QTRY_VERIFY(item->water() == h.globe->water());
    QVERIFY(sameWater(*h.globe->water(),
                      *buildWaterSnapshot(*h.results, *h.globe->frame(), &h.globe->heightField())));

    // Up again: the copy that came back from the worker goes as well.
    std::weak_ptr<const WaterSnapshot> rebuilt = h.globe->water();
    GlobeSceneItem::Uploads upAgain;
    upAgain.waterWhole = h.globe->water()->revision;
    upAgain.waterHeld = upAgain.waterWhole;
    item->reportUploadsForTests(upAgain);
    QTRY_VERIFY2(h.globe->water() && h.globe->water()->slim, "the view kept the rebuilt water");
    QVERIFY2(rebuilt.expired(), "a copy of the rebuilt water is still held");
}

void TestGlobeMeshView::onGroundMeshHasALocator()
{
    // Scalability S2 (2026-12-11): on the ground (the bed as the ground, or a terrain) the cells
    // are found per pixel by a locator built from the mesh's topology, with the ground's height
    // band under each of its leaves; the scene item holds both. S4 (2026-12-12): at the bed too
    // (the bed's depth is drawn from its tables), with the bed's band.
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    TerrainDisplayModel *display = h.window->terrainDisplay();
    display->setMeshPlacement(MeshPlacement::Draped);
    QTRY_VERIFY2(h.globe->mesh() && h.globe->mesh()->onGround, "the mesh is not on the ground");
    // One pass at a time: the pass that adopts the locator leaves its bands built in place (no
    // tiles to read at the bed: nothing for the worker).
    QVERIFY2(passesUntil([&] { return h.globe->meshLocator() != nullptr; }, 10000),
             "no locator on the ground");
    QVERIFY2(h.globe->meshLocatorBands() && !h.globe->meshBandsPending() &&
                 !h.globe->meshBandsBuiltOffGuiThread(),
             "the bands at the bed were not built in place with the locator");
    QCOMPARE(h.globe->meshLocator()->geomRevision, h.globe->mesh()->geomRevision);
    QCOMPARE(h.globe->meshLocator()->cellCount, h.globe->mesh()->cellCount);
    QVERIFY2(h.globe->meshLocatorBands(), "no bands");
    QCOMPARE(h.globe->meshLocatorBands()->locatorRevision, h.globe->meshLocator()->revision);
    QCOMPARE(h.globe->meshLocatorBands()->terrainRevision, quint64(0)); // the bed, no terrain
    QTest::qWait(100);
    QVERIFY2(h.globe->sceneItem()->meshLocator() == h.globe->meshLocator(),
             "the item does not hold the locator");
    QVERIFY2(h.globe->sceneItem()->meshLocatorBands() == h.globe->meshLocatorBands(),
             "the item does not hold the bands");
    const quint64 builds = h.globe->meshLocatorBuilds();
    QVERIFY(builds >= 1);

    // At the bed: a locator for the bare geometry, its bands the bed's (no terrain).
    display->setMeshPlacement(MeshPlacement::AtBed);
    QTRY_VERIFY(h.globe->mesh() && !h.globe->mesh()->onGround && h.globe->mesh()->ownDepth);
    QTRY_VERIFY2(h.globe->meshLocator() &&
                     h.globe->meshLocator()->geomRevision == h.globe->mesh()->geomRevision &&
                     h.globe->meshLocatorBands() &&
                     h.globe->meshLocatorBands()->terrainRevision == 0,
                 "no locator with the bed's bands at the bed");
    QTest::qWait(100);
    QVERIFY(h.globe->sceneItem()->meshLocator() == h.globe->meshLocator() &&
            h.globe->sceneItem()->meshLocatorBands() == h.globe->meshLocatorBands());

    // A terrain (the document's first: the mesh goes on it): the locator again, its bands from
    // the terrain's tiles.
    const QString dem = writeFlatDem(*h.globe, h.centerOf(kCells / 2),
                                     QStringLiteral("locator-flat-50m.tif"), 50.0);
    QVERIFY(!dem.isEmpty());
    TerrainSource source;
    source.path = dem;
    source.name = QStringLiteral("flat");
    display->setSource(source);
    QVERIFY2(QTest::qWaitFor([&] { return h.globe->terrain()->probe().ok; }, 10000), "no probe");
    QTRY_VERIFY2(h.globe->mesh() && h.globe->mesh()->onGround, "the mesh is not on the terrain");
    QTRY_VERIFY2(h.globe->meshLocator() && h.globe->meshLocatorBands() &&
                     h.globe->meshLocatorBands()->terrainRevision > 0,
                 "no locator with bands from the terrain");
    QTest::qWait(600); // the first tiles' re-placements
    QVERIFY(h.globe->sceneItem()->meshLocator() == h.globe->meshLocator());
    QVERIFY(h.globe->sceneItem()->meshLocatorBands() == h.globe->meshLocatorBands());
    // The leaves' bands hold the terrain, 50 m up, about the bed's mid heights.
    const auto locator = h.globe->meshLocator();
    const auto bands = h.globe->meshLocatorBands();
    QCOMPARE(bands->minMax.size(), locator->leaves.size() * 2);
    for (std::size_t l = 0; l < locator->leaves.size(); ++l) {
        const double lo = locator->leaves[l].midHeight + bands->minMax[2 * l];
        const double hi = locator->leaves[l].midHeight + bands->minMax[2 * l + 1];
        QVERIFY2(lo <= 50.0 && 50.0 <= hi,
                 qPrintable(QStringLiteral("leaf %1: the band %2..%3 misses the terrain at 50 m")
                                .arg(l)
                                .arg(lo)
                                .arg(hi)));
    }
}

void TestGlobeMeshView::aBurstOfTilesRebuildsTheBandsAlone()
{
    // Scalability S2 (2026-12-11): terrain tiles landing under the mesh rebuild the leaves'
    // height bands once per burst and never the locator (its tables depend on the geometry and
    // the relief alone).
    constexpr double kGround = 50.0;
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    const GeoFrame &frame = *h.globe->frame();
    const QString dem = writeFlatDem(*h.globe, h.centerOf(kCells / 2),
                                     QStringLiteral("bands-flat-50m.tif"), kGround);
    QVERIFY(!dem.isEmpty());
    TerrainSource source;
    source.path = dem;
    source.name = QStringLiteral("flat");
    h.window->terrainDisplay()->setSource(source);
    TerrainTileSource *terrain = h.globe->terrain();
    QVERIFY(terrain);
    QVERIFY2(QTest::qWaitFor([&] { return terrain->probe().ok; }, 10000), "no probe");
    QTRY_VERIFY2(h.globe->mesh() && h.globe->mesh()->onGround, "the mesh is not on the ground");
    QTRY_VERIFY2(h.globe->meshLocator() && h.globe->meshLocatorBands(), "no locator");
    QTest::qWait(600); // the probe's and the first tiles' re-placements
    std::vector<std::pair<double, double>> lonLat;
    for (const QPointF &p : h.results->m_sceneVerts) {
        double lon = 0.0;
        double lat = 0.0;
        QVERIFY(frame.canvasToGeodetic(p.x(), -p.y(), lon, lat));
        lonLat.emplace_back(lon, lat);
    }
    const int zoom = terrain->maxDataZoom();
    QVERIFY2(zoom >= 5, "the burst needs five zoom levels");
    std::vector<QSet<TileId>> batches;
    for (int z = zoom - 4; z <= zoom; ++z) {
        QSet<TileId> tiles;
        for (const auto &[lon, lat] : lonLat) {
            const TileId tile = TilePyramid::tileAt(lon, lat, z);
            if (!terrain->heightTile(tile, false))
                tiles.insert(tile);
        }
        if (!tiles.isEmpty())
            batches.push_back(tiles);
    }
    QVERIFY2(batches.size() >= 4,
             qPrintable(QStringLiteral("only %1 zoom levels were not cached").arg(batches.size())));
    const auto locator = h.globe->meshLocator();
    const auto bands = h.globe->meshLocatorBands();
    const quint64 locatorBuilds = h.globe->meshLocatorBuilds();
    const quint64 bandsBuilds = h.globe->meshBandsBuilds();
    const quint64 revision = terrain->drapeRevision();
    for (const QSet<TileId> &tiles : batches) {
        for (const TileId &tile : tiles)
            terrain->heightTile(tile, true);
        terrain->endFrame();
        QTest::qWait(60);
    }
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     for (const QSet<TileId> &tiles : batches)
                         for (const TileId &tile : tiles)
                             if (!terrain->heightTile(tile, false))
                                 return false;
                     return true;
                 },
                 10000),
             "the tiles over the mesh never came");
    QVERIFY(terrain->drapeRevision() > revision);
    QTest::qWait(600);
    QVERIFY2(h.globe->meshBandsBuilds() - bandsBuilds == 1,
             qPrintable(QStringLiteral("the burst built the bands %1 times, not once")
                            .arg(h.globe->meshBandsBuilds() - bandsBuilds)));
    QVERIFY2(h.globe->meshLocatorBuilds() == locatorBuilds,
             qPrintable(QStringLiteral("the burst built the locator %1 times")
                            .arg(h.globe->meshLocatorBuilds() - locatorBuilds)));
    QCOMPARE(h.globe->meshLocator(), locator);
    QVERIFY2(h.globe->meshLocatorBands() != bands, "the bands were not rebuilt");
    QVERIFY(h.globe->sceneItem()->meshLocatorBands() == h.globe->meshLocatorBands());
}

void TestGlobeMeshView::selectionChangesKeepTheColorsAndFields()
{
    // Owner 2026-12-10 ("selection ... non-responsive and laggy"): a highlight change asks the
    // view for a repaint as a style change does; the colors and the fields it rebuilds are the
    // same, so the view keeps its snapshots (the item's buffers stay, nothing is uploaded) and
    // only the selection flags change. A step, or an edge row's color, still recolors. With the
    // results, then with a mesh layer alone.
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    QVERIFY(h.showTime(kWetTime));
    OpenSWMM::Render::ResultScalarSublayer *row = h.results->depthResultSublayer();
    QVERIFY(row && row->fillStyle());
    row->setVisible(true);
    row->fillStyle()->setCellFill(true);
    row->fillStyle()->setSmoothFill(true); // Phase D: a field drawn per pixel too
    QTRY_VERIFY2(h.globe->meshFields() && !h.globe->meshFields()->layers.empty(), "no field");
    QTest::qWait(100);
    const auto mesh = h.globe->mesh();
    const auto colors = h.globe->meshColors();
    const auto fields = h.globe->meshFields();
    QVERIFY(mesh && colors && fields);
    const int a = h.wetCellFrom(0);
    QVERIFY(a >= 0);
    h.results->highlightCells({a});
    QTRY_VERIFY2(h.globe->meshSelection() && h.globe->meshSelection()->selectedCount == 1 &&
                     h.globe->meshSelection()->flags[std::size_t(a)] == 1,
                 "the selection did not reach the view");
    QVERIFY2(h.globe->meshColors() == colors, "the selection change rebuilt the colors");
    QVERIFY2(h.globe->meshFields() == fields, "the selection change rebuilt the fields");
    QVERIFY2(h.globe->mesh() == mesh, "the selection change rebuilt the mesh");
    QCOMPARE(h.globe->sceneItem()->meshColors(), colors);
    QCOMPARE(h.globe->sceneItem()->meshFields(), fields);
    h.results->clearHighlights();
    QTRY_VERIFY(h.globe->meshSelection() && h.globe->meshSelection()->selectedCount == 0);
    QVERIFY(h.globe->meshColors() == colors && h.globe->meshFields() == fields);
    // The edge row's color: new colors.
    OpenSWMM::Render::MeshEdgeSublayer *edges = h.results->meshEdgeSublayer();
    QVERIFY(edges && edges->edgeStyle());
    edges->setVisible(true);
    edges->edgeStyle()->setColor(QColor(10, 200, 30));
    QTRY_VERIFY2(h.globe->meshColors() != colors &&
                     h.globe->meshColors()->edgeColor.rgb() == QColor(10, 200, 30).rgb(),
                 "the edge row's color changed no colors");
    // A step: new colors.
    const auto styled = h.globe->meshColors();
    const int to = h.results->currentTimeIndex() == 0 ? 1 : 0;
    h.results->setCurrentTimeIndex(to);
    QTRY_VERIFY2(h.globe->meshColors() != styled && h.globe->meshColors()->time == to,
                 "the step changed no colors");

    // The mesh layer alone: its highlighted triangles.
    h.results->setVisible(false);
    QVERIFY(h.addMeshLayer());
    QTRY_VERIFY(h.globe->mesh() && h.globe->mesh() != mesh && h.globe->meshColors() &&
                h.globe->meshColors()->time == -1);
    QTest::qWait(100);
    const auto meshColors = h.globe->meshColors();
    h.meshLayer->setHighlightedTriangles({a});
    QTRY_VERIFY2(h.globe->meshSelection() && h.globe->meshSelection()->selectedCount == 1,
                 "the mesh layer's selection did not reach the view");
    QVERIFY2(h.globe->meshColors() == meshColors,
             "the mesh layer's selection change rebuilt its colors");
}

void TestGlobeMeshView::selectedVerticesAndEdgesReachThe3DView()
{
    // Owner 2026-12-10: the mesh layer's highlighted edges and vertices (the edge, vertex and
    // boundary condition tools' picks) reach the 3D view's selection, its vertex markers the
    // item's, with the mesh layer alone and with the results shown over it; the colors stay.
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addMeshLayer());
    QVERIFY(h.waitForMesh());
    QTest::qWait(100);
    const auto mesh = h.globe->mesh();
    const auto colors = h.globe->meshColors();
    QVERIFY(mesh && colors);
    QCOMPARE(mesh->cellEdges.size(), std::size_t(kCells));
    const int vertex = h.meshLayer->mesh().triangles[0].v0;
    // S4: bare at its bed the geometry places no vertex; the selection places the marker.
    QVERIFY(vertex >= 0 && std::size_t(vertex) < mesh->vertexPlaced.size() &&
            mesh->vertexPlaced[std::size_t(vertex)]);
    const quint32 edge = mesh->cellEdges[0][0];
    QVERIFY(edge != kNoMeshEdge);
    const int rowMarkers = h.globe->meshVertices() ? h.globe->meshVertices()->count : 0;
    h.meshLayer->setHighlightedEdges({mesh::edgeSlot(0, 0)});
    QTRY_VERIFY2(h.globe->meshSelection() && h.globe->meshSelection()->selectedEdges == 1,
                 "the edge did not reach the view");
    QCOMPARE(h.globe->meshSelection()->edgeFlags[edge], quint8(1));
    QCOMPARE(h.globe->meshSelection()->selectedCount, 0);
    h.meshLayer->setHighlightedVertices({vertex});
    QTRY_VERIFY2(h.globe->meshSelection()->selectedVertices == 1,
                 "the vertex did not reach the view");
    QTRY_VERIFY2(h.globe->sceneItem()->meshVertices() &&
                     h.globe->sceneItem()->meshVertices()->count == rowMarkers + 1,
                 "the vertex marker did not reach the item");
    QVERIFY2(h.globe->meshColors() == colors, "the picks rebuilt the colors");
    QCOMPARE(h.globe->mesh(), mesh);
    // Cleared: none; the item's markers are the rows' again.
    h.meshLayer->setHighlightedEdges({});
    h.meshLayer->setHighlightedVertices({});
    QTRY_VERIFY(h.globe->meshSelection()->selectedEdges == 0 &&
                h.globe->meshSelection()->selectedVertices == 0);
    QTRY_COMPARE(h.globe->sceneItem()->meshVertices(), h.globe->meshVertices());

    // With the results shown (they draw the mesh over the mesh layer's rows) the picks still show.
    QVERIFY(h.addResults());
    QTRY_VERIFY(h.globe->mesh() && h.globe->mesh() != mesh);
    QVERIFY(h.showTime(kWetTime));
    QTest::qWait(100);
    const auto resultsMesh = h.globe->mesh();
    const auto resultsColors = h.globe->meshColors();
    QVERIFY(resultsColors && resultsColors->time == kWetTime);
    QVERIFY(resultsMesh->cellEdges[0][0] != kNoMeshEdge);
    h.meshLayer->setHighlightedEdges({mesh::edgeSlot(0, 0)});
    h.meshLayer->setHighlightedVertices({vertex});
    QTRY_VERIFY2(h.globe->meshSelection() && h.globe->meshSelection()->selectedEdges == 1 &&
                     h.globe->meshSelection()->selectedVertices == 1,
                 "the picks did not reach the view with the results shown");
    QCOMPARE(h.globe->meshSelection()->edgeFlags[resultsMesh->cellEdges[0][0]], quint8(1));
    QTRY_VERIFY(h.globe->sceneItem()->meshVertices() &&
                h.globe->sceneItem()->meshVertices()->count >= 1);
    QVERIFY2(h.globe->meshColors() == resultsColors, "the picks rebuilt the results' colors");
    // A results cell too: both in one selection.
    const int a = h.wetCellFrom(0);
    QVERIFY(a >= 0);
    h.results->highlightCells({a});
    QTRY_VERIFY(h.globe->meshSelection()->selectedCount == 1);
    QCOMPARE(h.globe->meshSelection()->selectedEdges, 1);
    QCOMPARE(h.globe->meshSelection()->selectedVertices, 1);
    // The mesh layer hidden: 2D draws none of its highlights, nor does 3D.
    h.meshLayer->setVisible(false);
    QTRY_VERIFY2(h.globe->meshSelection() && h.globe->meshSelection()->selectedEdges == 0 &&
                     h.globe->meshSelection()->selectedVertices == 0,
                 "a hidden mesh layer's picks still show");
    QCOMPARE(h.globe->meshSelection()->selectedCount, 1);
}

void TestGlobeMeshView::aSmoothFillDrawsOverTheCellsOnTheGround()
{
    // Phase D (owner 2026-12-09, "Paint into drape"; 2026-12-10: the drape retired): with the
    // mesh on the ground, the depth row's smooth fill (a display 2D draws per pixel) is drawn by
    // the mesh pass over the 3D cells, not painted into the imagery, and the cells carry only
    // the rows under it.
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    OpenSWMM::Render::ResultScalarSublayer *row = h.results->depthResultSublayer();
    QVERIFY(row && row->fillStyle());
    row->setVisible(true);
    row->fillStyle()->setCellFill(true);
    row->fillStyle()->setSmoothFill(true);
    row->fillStyle()->setFilledContours(false);
    QVERIFY(h.results->smoothDepthFillSublayer() &&
            h.results->smoothDepthFillSublayer()->isVisible());
    QVERIFY(h.showTime(kWetTime));
    // The deepest cell at the step, from the results (the cells' colors carry only the rows
    // under the fields).
    int cell = -1;
    float deepest = 0.0f;
    for (int c = 0; c < kCells; ++c) {
        float depth = 0.0f;
        if (h.results->source()->readDepthAt(kWetTime, c, depth) && depth > deepest) {
            deepest = depth;
            cell = c;
        }
    }
    QVERIFY2(cell >= 0, "no wet cell at the step");

    QTest::qWait(200); // the imagery sync
    const int drawn = drawnImageryLayers(*h.globe);
    h.window->terrainDisplay()->setMeshPlacement(MeshPlacement::Draped);
    QTRY_VERIFY(h.globe->heightField().meshOnGround());
    QTRY_VERIFY2(h.globe->mesh() && h.globe->mesh()->onGround, "the mesh is not on the ground");
    QTRY_VERIFY2(h.globe->meshFields() && !h.globe->meshFields()->layers.empty(),
                 "no fields on the ground");
    const quint32 under = h.globe->meshColors()->colors[std::size_t(cell)];
    QVERIFY2((under >> 24) == 0u, "the cells still carry the depth fill under the field");
    // The mesh pass draws the field over the 3D cells; nothing is painted into the imagery.
    QVERIFY2(h.globe->sceneItem()->mesh() == h.globe->mesh(), "no 3D cells on the ground");
    QCOMPARE(h.globe->sceneItem()->meshFields(), h.globe->meshFields());
    QTest::qWait(200);
    QCOMPARE(drawnImageryLayers(*h.globe), drawn);
}

void TestGlobeMeshView::meshLabelsFollowTheRows()
{
    // Phase D, D4 (owner 2026-12-09, "Paint into drape"): the depth isolines' labels along their
    // lines and the depth row's cell labels show in the 3D view as 2D places them, on the mesh as
    // drawn: on a terrain above the beds, painted on it they show; at the beds under it, the
    // terrain hides them. The rows' labels off, none.
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    QVERIFY(h.showTime(kWetTime));
    OpenSWMM::Render::IsolineSublayer *lines = h.results->isolineSublayer();
    QVERIFY(lines && lines->isolineStyle());
    lines->setVisible(true);
    lines->isolineStyle()->setLabels(true);
    const QPointF middle = h.centerOf(kCells / 2);
    h.lookDownAt(middle, h.shown(h.bedOf(kCells / 2)), 300.0);
    QTRY_VERIFY2(h.globe->meshLabels(), "no labels with the isolines' on");
    QTRY_VERIFY2(!h.globe->placedMeshLabels().empty(), "no isoline label in view");
    const QRectF view(h.globe->rect());
    for (const PlacedMeshLabel &label : h.globe->placedMeshLabels()) {
        bool level = false;
        label.text.toDouble(&level);
        QVERIFY2(level, qPrintable(label.text)); // a level, without units
        QVERIFY(view.contains(label.center));
        QCOMPARE(label.color, lines->isolineStyle()->color());
    }
    // The overlay paints them.
    QWidget *overlay = h.globe->sceneOverlay();
    QImage painted(overlay->size(), QImage::Format_ARGB32_Premultiplied);
    painted.fill(Qt::transparent);
    overlay->render(&painted);
    const PlacedMeshLabel first = h.globe->placedMeshLabels().front();
    const QSizeF box = meshLabelSize(first.text, first.fontPt);
    int ink = 0;
    for (int y = int(first.center.y() - box.height() / 2); y <= first.center.y() + box.height() / 2;
         ++y)
        for (int x = int(first.center.x() - box.width() / 2);
             x <= first.center.x() + box.width() / 2; ++x)
            if (painted.valid(x, y) && qAlpha(painted.pixel(x, y)) > 0)
                ++ink;
    QVERIFY2(ink > 0, "the overlay paints nothing at the first label");
    // Close and tilted (the mesh is 40 m across), the view's ground box reaches far off the
    // screen: still only labels on it.
    Vec3d target;
    QVERIFY(h.globe->frame()->canvasToWorld(middle.x(), middle.y(), h.shown(h.bedOf(kCells / 2)),
                                            target));
    h.globe->camera()->setMode(SceneCameraModel::Mode::Perspective);
    h.globe->camera()->lookAt(target, 12.0, 30.0, 70.0);
    QTRY_VERIFY2(!h.globe->placedMeshLabels().empty(), "no isoline label in the tilted view");
    for (const PlacedMeshLabel &label : h.globe->placedMeshLabels())
        QVERIFY2(view.contains(label.center), qPrintable(QStringLiteral("%1 at %2, %3")
                                                             .arg(label.text)
                                                             .arg(label.center.x())
                                                             .arg(label.center.y())));
    h.lookDownAt(middle, h.shown(h.bedOf(kCells / 2)), 300.0);
    // The depth row's cell labels too: value [units].
    OpenSWMM::Render::ResultScalarSublayer *row = h.results->depthResultSublayer();
    QVERIFY(row && row->fillStyle());
    row->setVisible(true);
    row->fillStyle()->setCellLabels(true);
    const auto cellLabels = [&] {
        const std::vector<PlacedMeshLabel> placed = h.globe->placedMeshLabels();
        return std::count_if(placed.begin(), placed.end(), [](const PlacedMeshLabel &label) {
            return label.text.contains(QStringLiteral(" ["));
        });
    };
    QTRY_VERIFY2(cellLabels() > 0, "no cell label in view");

    // A flat 50 m terrain over beds of about 10 m.
    constexpr double kGround = 50.0;
    double lon = 0.0;
    double lat = 0.0;
    QVERIFY(h.globe->frame()->canvasToGeodetic(middle.x(), middle.y(), lon, lat));
    const double west = std::floor(lon) - 0.5;
    const double north = std::ceil(lat) + 0.5;
    const QString path =
        QStringLiteral(SWMMVIS_GLOBE_TEST_OUTPUT) + QStringLiteral("/labels-flat-50m.tif");
    {
        GDALAllRegister();
        GDALDriver *driver = GetGDALDriverManager()->GetDriverByName("GTiff");
        QVERIFY(driver);
        constexpr int kPixels = 400; // 0.005 degrees each
        GDALDataset *ds =
            driver->Create(path.toUtf8().constData(), kPixels, kPixels, 1, GDT_Float32, nullptr);
        QVERIFY(ds);
        double transform[6] = {west, 2.0 / kPixels, 0.0, north, 0.0, -2.0 / kPixels};
        ds->SetGeoTransform(transform);
        OGRSpatialReference wgs84;
        wgs84.importFromEPSG(4326);
        char *wkt = nullptr;
        wgs84.exportToWkt(&wkt);
        ds->SetProjection(wkt);
        CPLFree(wkt);
        std::vector<float> heights(std::size_t(kPixels) * kPixels, float(kGround));
        const CPLErr written = ds->GetRasterBand(1)->RasterIO(
            GF_Write, 0, 0, kPixels, kPixels, heights.data(), kPixels, kPixels, GDT_Float32, 0, 0);
        GDALClose(ds);
        QCOMPARE(written, CE_None);
    }
    TerrainSource source;
    source.path = path;
    source.name = QStringLiteral("flat");
    h.window->terrainDisplay()->setSource(source);
    QVERIFY2(QTest::qWaitFor([&] { return h.globe->terrain()->probe().ok; }, 10000), "no probe");
    h.window->terrainDisplay()->setMeshPlacement(MeshPlacement::Draped);
    QTRY_VERIFY2(h.globe->heightField().meshOnGround() && !h.globe->placedMeshLabels().empty(),
                 "no label on the terrain");
    h.window->terrainDisplay()->setMeshPlacement(MeshPlacement::AtBed);
    QTRY_VERIFY2(!h.globe->heightField().meshOnGround() && h.globe->placedMeshLabels().empty(),
                 "labels show through the terrain from the beds under it");
    QVERIFY(h.globe->meshLabels());

    lines->isolineStyle()->setLabels(false);
    row->fillStyle()->setCellLabels(false);
    QTRY_VERIFY2(!h.globe->meshLabels(), "labels stay with the rows' labels off");
}

void TestGlobeMeshView::theViewBuildsTheLocatorAtTheBed()
{
    // S4 (2026-12-12): at its bed (here under the plane Ground) the view builds the locator off
    // the GUI thread and a bare geometry that owns its depth (no chunks, the skirt alone), and a
    // step in the fast regime takes the values on the GPU there as it does on the ground.
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults(true)); // the fast regime off the GUI thread, as the app's layers run
    TerrainDisplayModel *display = h.window->terrainDisplay();
    display->setHeightSource(HeightSource::ReferencePlane);
    display->setMeshPlacement(MeshPlacement::AtBed);
    QVERIFY2(h.waitForMesh(), "the view built no mesh");
    QTRY_VERIFY2(h.globe->mesh() && !h.globe->mesh()->onGround, "the mesh is not at its bed");
    QCOMPARE(h.globe->heightField().kind(), HeightField::SurfaceKind::Reference);
    QVERIFY2(h.globe->mesh()->ownDepth, "the geometry at the bed does not own its depth");
    QVERIFY2(h.globe->mesh()->chunks.empty(),
             qPrintable(QStringLiteral("the geometry at the bed carries %1 chunks")
                            .arg(h.globe->mesh()->chunks.size())));
    QVERIFY2(!h.globe->mesh()->skirt.empty(), "no skirt at the bed over the plane");
    QTRY_VERIFY2(h.globe->meshLocator() != nullptr, "no locator at the bed");
    QVERIFY2(h.globe->meshLocatorBuiltOffGuiThread(), "the locator was built on the GUI thread");
    QVERIFY(h.globe->meshLocatorBuilds() >= 1);
    QTRY_VERIFY(h.globe->sceneItem()->meshLocator() == h.globe->meshLocator());
    // A step: the values on the GPU, the cell colors left alone.
    const std::shared_ptr<const MeshColorsSnapshot> colors = h.globe->meshColors();
    QVERIFY(colors);
    h.results->setCurrentTimeIndex(kWetTime);
    const bool fastFrame = QTest::qWaitFor(
        [&] {
            return h.results->currentTimeIndex() == kWetTime && !h.results->surfaceBusy() &&
                   h.results->fastSurfaceValues() &&
                   h.results->fastSurfaceValues()->frame == kWetTime;
        },
        30000);
    qInfo("the layer at the wet step: time %d, busy %d, fast published %d, values %s",
          h.results->currentTimeIndex(), int(h.results->surfaceBusy()),
          int(h.results->fastSurfacePublished()), h.results->fastSurfaceValues() ? "yes" : "none");
    QVERIFY2(fastFrame, "the layer published no fast frame at the wet step");
    QTRY_VERIFY2_WITH_TIMEOUT(h.globe->meshValues() && h.globe->meshValues()->time == kWetTime,
                              "the step at the bed did not take the values", 30000);
    QVERIFY2(h.globe->meshColors() == colors, "the step at the bed rebuilt the cell colors");
}

void TestGlobeMeshView::terrainBandsLandingAtTheBedAreDropped()
{
    // S4 (2026-12-12): the locator stays across a placement change (its tables never read the
    // placement), so a terrain bands build still running when the mesh goes to its bed must not
    // be adopted there: the bed's own bands, built in place, stay. Every thread of the global
    // pool is held while the placement changes, so the build is still queued.
    constexpr double kGround = 50.0;
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResults());
    QVERIFY(h.waitForMesh());
    TerrainDisplayModel *display = h.window->terrainDisplay();
    const QString dem = writeFlatDem(*h.globe, h.centerOf(kCells / 2),
                                     QStringLiteral("bands-bed-flat-50m.tif"), kGround);
    QVERIFY(!dem.isEmpty());
    TerrainSource source;
    source.path = dem;
    source.name = QStringLiteral("flat");
    display->setSource(source); // the document's first terrain: the mesh goes on it
    QTRY_VERIFY2_WITH_TIMEOUT(bandsHold(*h.globe, kGround), "the bands never held the terrain",
                              15000);
    QTRY_VERIFY(!h.globe->meshBandsPending() && !h.globe->meshLocatorPending());
    // 2026-12-21: the terrain's last tiles re-place the mesh kDrapeSettleMs after they land
    // (GlobeView::onDrapeSettled) and build the bands again; a settle once the pool is held below
    // builds the bed's own bands before the check that the terrain's are kept (a race: 9 of 44
    // contended runs). So the drape first stands still for a second, the bands take its last
    // revision, and that build is done.
    TerrainTileSource *terrain = h.globe->terrain();
    quint64 drape = terrain->drapeRevision();
    QElapsedTimer still;
    still.start();
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     if (terrain->drapeRevision() != drape) {
                         drape = terrain->drapeRevision();
                         still.restart();
                     }
                     return still.elapsed() >= 1000;
                 },
                 15000),
             "the terrain's tiles kept landing under the mesh");
    QVERIFY(QMetaObject::invokeMethod(h.globe, "invalidateMeshBands", Qt::DirectConnection));
    QTRY_VERIFY(!h.globe->meshBandsPending() && !h.globe->meshLocatorPending());
    const auto locator = h.globe->meshLocator();

    QThreadPool *pool = QThreadPool::globalInstance();
    const int threads = pool->maxThreadCount();
    QSemaphore gate;
    std::atomic<int> held{0};
    bool released = false;
    const auto release = [&] {
        if (!released)
            gate.release(threads);
        released = true;
    };
    const auto cleanup = qScopeGuard([&] {
        release();
        pool->waitForDone(10000);
    });
    for (int i = 0; i < threads; ++i)
        pool->start([&] {
            held.fetch_add(1);
            gate.acquire();
        });
    QVERIFY2(QTest::qWaitFor([&] { return held.load() == threads; }, 10000),
             "the pool's threads were not all held");
    QVERIFY(QMetaObject::invokeMethod(h.globe, "invalidateMeshBands", Qt::DirectConnection));
    QVERIFY2(h.globe->meshBandsPending(), "no bands build waiting");
    const auto terrainBands = h.globe->meshLocatorBands();
    // S5b: the bed's geometry is built on a worker too, queued behind the bands build and a
    // second hold: one thread let go runs the bands build alone, which lands while the mesh
    // waits for its bed geometry (the placement, not the geometry shown, decides).
    QSemaphore gate2;
    std::atomic<bool> held2{false};
    const auto cleanup2 = qScopeGuard([&] { // every hold let go and done before gate2 goes
        release();
        gate2.release();
        pool->waitForDone(10000);
    });
    pool->start([&] {
        held2 = true;
        gate2.acquire();
    });
    const quint64 builds = h.globe->meshGeometryBuilds();
    display->setMeshPlacement(MeshPlacement::AtBed);
    QTRY_VERIFY2(h.globe->meshGeometryBuilds() == builds + 1, "no bed geometry build started");
    QVERIFY2(h.globe->mesh() && h.globe->mesh()->onGround,
             "the terrain's geometry went before the bed's came");
    QCOMPARE(h.globe->meshLocator(), locator); // kept
    QVERIFY2(h.globe->meshBandsPending(), "the terrain's build is no longer waiting");
    gate.release(1); // one thread: the bands build, then the second hold
    // One pass at a time: the bands the build's landing leaves.
    QVERIFY2(passesUntil([&] { return !h.globe->meshBandsPending(); }, 10000),
             "the terrain's build never ended");
    QVERIFY2(h.globe->meshLocatorBands() == terrainBands,
             "the terrain's bands were taken once the mesh left the terrain");
    QTRY_VERIFY2(held2.load(), "the second hold never ran");
    QVERIFY2(h.globe->mesh()->onGround, "the bed's geometry was built before the bands landed");
    gate.release(threads - 1);
    released = true;
    gate2.release();
    QTRY_VERIFY2(h.globe->mesh() && !h.globe->mesh()->onGround && h.globe->mesh()->ownDepth,
                 "the mesh is not bare at its bed");
    QCOMPARE(h.globe->meshLocator(), locator); // kept
    QTRY_VERIFY(!h.globe->meshBandsPending());
    const auto bands = h.globe->meshLocatorBands();
    QVERIFY2(bands && bands->minMax.size() == locator->leaves.size() * 2, "no bands at the bed");
    for (std::size_t l = 0; l < locator->leaves.size(); ++l) {
        const double lo = locator->leaves[l].midHeight + bands->minMax[2 * l];
        const double hi = locator->leaves[l].midHeight + bands->minMax[2 * l + 1];
        QVERIFY2(hi < kGround,
                 qPrintable(QStringLiteral("leaf %1: the band %2..%3 m holds the terrain at %4 m:"
                                           " the terrain's bands were taken at the bed")
                                .arg(l)
                                .arg(lo)
                                .arg(hi)
                                .arg(kGround)));
    }
    QVERIFY(h.globe->sceneItem()->meshLocatorBands() == bands);
}

void TestGlobeMeshView::theGroundwaterTableRowIsListedOnlyWithATable()
{
    // The row is in the layer's list either way (saved, restored); the tree and the style panel
    // show it only for results that carry a water table.
    Harness plain;
    QVERIFY(plain.open());
    QVERIFY(plain.addResults());
    auto *row = plain.results->groundwaterTableSublayer();
    QVERIFY(row);
    QVERIFY(plain.results->sublayers().contains(row));
    QVERIFY(!plain.results->sublayerListed(row));
    QVERIFY(!resultsHaveGroundwaterTable(*plain.results));

    const QString path = fixtureWithWaterTable();
    QVERIFY2(!path.isEmpty(), "could not write the water-table fixture");
    Harness with;
    QVERIFY(with.open());
    QVERIFY(with.addResultsFile(path, kCells));
    QVERIFY(with.results->sublayerListed(with.results->groundwaterTableSublayer()));
    QVERIFY(resultsHaveGroundwaterTable(*with.results));
}

void TestGlobeMeshView::theGroundwaterTableRowDrawsTheTableIn3D()
{
    const QString path = fixtureWithWaterTable();
    QVERIFY2(!path.isEmpty(), "could not write the water-table fixture");
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.addResultsFile(path, kCells));
    QVERIFY(h.addMeshLayer());
    QVERIFY(h.waitForMesh());
    QVERIFY(h.waitForWater());
    QVERIFY(h.showTime(kWetTime));
    auto *row = h.results->groundwaterTableSublayer();
    auto *water = h.results->waterSurfaceSublayer();
    QVERIFY(row && water && row->tableStyle());
    GlobeSceneItem *item = h.globe->sceneItem();
    QVERIFY(item);

    // Shown by default: one level a vertex, on the water's own triangles, the table less the bed
    // (half a metre under the bed, 0.1 m higher a report).
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     const auto table = item->groundwaterTable();
                     return table && item->water() &&
                            table->vertexCount == item->water()->vertexCount;
                 },
                 5000),
             "the view never published the water table");
    {
        const auto table = item->groundwaterTable();
        int flagged = 0;
        double low = 1e9, high = -1e9;
        for (int v = 0; v < table->vertexCount; ++v) {
            const float *texel = &table->texels[std::size_t(v) * 4];
            if (texel[3] != 1.0f)
                continue;
            ++flagged;
            low = std::min(low, double(texel[0]));
            high = std::max(high, double(texel[0]));
        }
        QCOMPARE(flagged, table->vertexCount);
        // Cell values averaged onto the vertices, less each vertex's own bed: within the few
        // millimetres between a cell's bed and its corners' (well under a report's 0.1 m).
        const double expected = -0.5 + 0.1 * kWetTime;
        QVERIFY2(std::abs(low - expected) < 0.05 && std::abs(high - expected) < 0.05,
                 qPrintable(QStringLiteral("table less bed %1..%2, expected %3")
                                .arg(low).arg(high).arg(expected)));
        // 2026-12-27: at this report the cells' tables stand at their own beds, so their mean
        // stands over the vertices that lie lower. The table never shows above the ground: it
        // is kept a centimeter under it there.
        QVERIFY2(high <= -0.0099,
                 qPrintable(QStringLiteral("the table stands %1 m over the ground").arg(high)));
    }
    QVERIFY(item->groundwaterTableLook().opacity > 0.0);
    QCOMPARE(item->groundwaterTableLook().color, row->tableStyle()->color());

    // Its style reaches the view.
    row->tableStyle()->setColor(QColor(0xC0, 0x30, 0x30));
    QVERIFY(QTest::qWaitFor(
        [&] { return item->groundwaterTableLook().color == QColor(0xC0, 0x30, 0x30); }, 3000));
    const bool shaded = row->tableStyle()->shaded();
    row->tableStyle()->setShaded(!shaded);
    QVERIFY(QTest::qWaitFor([&] { return item->groundwaterTableLook().shaded == !shaded; }, 3000));
    row->setOpacity(0.4);
    QVERIFY(QTest::qWaitFor(
        [&] { return std::abs(item->groundwaterTableLook().opacity - 0.4) < 1e-6; }, 3000));

    // A later report: the table rises with it.
    QVERIFY(h.showTime(kWetTime - 1));
    QVERIFY(QTest::qWaitFor(
        [&] {
            const auto table = item->groundwaterTable();
            return table && std::abs(table->texels[0] - float(-0.5 + 0.1 * (kWetTime - 1))) < 0.05;
        },
        3000));

    // The table alone: the water's triangles stay for it; the water draws nothing.
    water->setVisible(false);
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     return item->water() && item->groundwaterTable() &&
                            item->waterLook().opacity == 0.0;
                 },
                 3000),
             "hiding the water dropped the table's triangles");

    // Hidden too: neither is drawn and the triangles go.
    row->setVisible(false);
    QVERIFY(QTest::qWaitFor(
        [&] {
            return !item->groundwaterTable() && item->groundwaterTableLook().opacity == 0.0 &&
                   !item->water();
        },
        3000));
}

#include "test_globe_mesh_view.moc"

