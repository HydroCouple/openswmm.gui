/**
 * @file      test_globe_network_view.cpp
 * @brief     3D globe viewer P4: the model's network in a real project window's 3D view.
 * @details   A project window on scene_network.inp (EPSG:3857) with the 3D Scene shown and a DEM
 *            the test writes as the active terrain, so the network is elevated (C2 runs from 9 m
 *            to 8 m, under the ground). Offscreen the scene does not render, so the test asks for
 *            the DEM's tiles as the renderer's frames would.
 *            - P4.2 (sub-plan R10, owner decision 2026-12-07: "CPU pick"): in a tilted perspective
 *              view, GlobeView::toMapCoords at the pixel of C2's middle gives C2's canvas point,
 *              where the terrain under that pixel lies some 35 canvas units south: Select, Identify
 *              and the other 2D tools pick the buried pipe unchanged.
 *            - P4.3 (R9): with labels on, the overlay paints J2's, O1's and C2's names at
 *              LabelPainter::labelRect of their anchors' pixels (on the terrain) seen from the
 *              north; from the south a ridge hides the anchors and no label is painted; with
 *              labels off none is.
 *            - P4.5 (the P4 gate): an Add Node and a node move (the Select tool's edit handle, in
 *              an edit session, auto length on) made in 2D and in 3D plan view at the same point
 *              give the same undo command, coordinates within 1 mm and conduit lengths. A tool
 *              that places or moves geometry offers the plan lock (R8) once per activation, or
 *              locks at once with Preferences › 3D View › Lock plan view while editing.
 *            - P4.6a (R11): with a run of the fixture on the canvas as a results layer, every
 *              node and link the 2D results layer paints has that color in the 3D network
 *              (SWMMResultsLayer::displayedColors, which the 2D items' brushes and pens equal), and
 *              none it hides; a step recolors the network without rebuilding it; hidden, the
 *              results layer colors nothing.
 *            - P4.7 (R17): a change of the network placement rebuilds the 3D network in it.
 *            - Pipe fullness (owner 2026-12-09): the results' "Pipe fullness (3D)" row fills the
 *              tubes at the step, follows the row and the placement, and is handed to the item.
 *            - Extrusion (owner 2026-12-09): the Subcatchments' prisms stand on the DEM, a pixel
 *              on a cap picks the subcatchment, a Result source's step changes the heights only.
 *            Fixtures go to tests/output/globe3d/p4/view.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "core/preferencesmanager.h"
#include "layers/gisrasterlayer.h"
#include "layers/gisvectorlayer.h"
#include "layers/swmm2dmeshlayer.h"
#include "layers/swmmelementsymboladapter.h"
#include "layers/swmmmodellayer.h"
#include "layers/swmmresultslayer.h"
#include "map/mapcanvas.h"
#include "map/mapundostack.h"
#include "map/spatialreferencesystem.h"
#include "map/tools/maptooladdnode.h"
#include "map/tools/maptoolidentify.h"
#include "map/tools/maptoolpan.h"
#include "map/tools/maptoolselect.h"
#include "map/tools/maptoolselectprofile.h"
#include "plot/profileplotwidget.h"
#include "project/modelannotations.h"
#include "project/openswmmvisworkspace.h"
#include "render/attributesource.h"
#include "render/ifeaturerenderer.h"
#include "render/isublayerhost.h"
#include "render/labelpainter.h"
#include "render/markershape.h"
#include "render/renderers/singlesymbolrenderer.h"
#include "render/sizechannel.h"
#include "render/sublayers/feature/featuresublayer.h"
#include "render/sublayers/feature/featuresublayerstyle.h"
#include "render/sublayers/feature/featuresublayer.h"
#include "render/sublayers/feature/featuresublayerstyle.h"
#include "render/sublayers/pipefullnesssublayer.h"
#include "render/sublayers/surchargesublayer.h"
#include "render/symbollayer.h"
#include "render/symbolstyle.h"
#include "scene/catchmentsnapshot.h"
#include "scene/extrusionsnapshot.h"
#include "scene/geoframe.h"
#include "scene/globesceneitem.h"
#include "scene/globeview.h"
#include "scene/heightfield.h"
#include "scene/networksnapshot.h"
#include "scene/scenecameramodel.h"
#include "scene/scenemath.h"
#include "scene/scenenavigationcontroller.h"
#include "scene/sceneoverlaywidget.h"
#include "scene/terraintilesource.h"
#include "scene/tilepyramid.h"
#include "swmmvisprojectwindow.h"
#include "ui/dialogs/editors/featurestyleeditor.h"
#include "ui/dialogs/editors/swmmelementsymboleditor.h"
#include "ui/dialogs/profileplotdialog.h"
#include "ui/panels/attributetablepanel.h"
#include "ui/panels/objectbrowserpanel.h"
#include "ui/widgets/dashstylecombo.h"
#include "ui/widgets/planlockchip.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFontMetricsF>
#include <QHashFunctions>
#include <QGraphicsItem>
#include <QGraphicsScene>
#include <QGroupBox>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>
#include <QMenu>
#include <QApplication>
#include <QLineEdit>
#include <QLineF>
#include <QMetaProperty>
#include <QMouseEvent>
#include <QSettings>
#include <QSignalSpy>
#include <QTest>
#include <QTextStream>
#include <QTreeView>

#include <gdal_priv.h>
#include <ogr_spatialref.h>
#include <openswmm/engine/openswmm_engine.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <optional>
#include <set>
#include <utility>
#include <vector>

using namespace openswmmvis::scene;

namespace
{

constexpr double kGround = 30.0; ///< The DEM's height, meters.
/*! \brief The middle of scene_network.inp's C2 (J2 to O1, inverts 9 and 8 m) in EPSG:3857. */
constexpr double kC2X = 1161400.0;
constexpr double kC2Y = 7430000.0;
constexpr double kC2Axis = 9.0; ///< Half its 1 m depth over its invert line (P4.4).
/*! \brief J2 and O1, C2's ends. */
constexpr double kJ2X = 1161300.0;
constexpr double kO1X = 1161500.0;
/*! \brief A spot clear of every node, link and subcatchment (over 100 canvas units). */
constexpr double kFreeX = 1161200.0;
constexpr double kFreeY = 7430100.0;
/*! \brief A ridge across the model's south, 80 canvas units clear of the nodes. */
constexpr double kRidgeSouth = 7429850.0;
constexpr double kRidgeNorth = 7429920.0;
constexpr double kRidge = 150.0;

QString fixture(const QString &name)
{
    return QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral("."))).filePath(name);
}

QString outputDir()
{
    const QString dir = QStringLiteral(SWMMVIS_GLOBE_TEST_OUTPUT) + QStringLiteral("/view");
    QDir().mkpath(dir);
    return dir;
}

/*! \brief The DEM's edges in EPSG:3857. */
constexpr double kDemWest = 1160500.0;
constexpr double kDemNorth = 7430500.0;
constexpr double kDemEast = 1162000.0;
constexpr double kDemSouth = 7429500.0;

/*! \brief A DEM in EPSG:3857 over the model, 10-unit cells, \p height at each cell center. */
QString writeGround(const QString &name, const std::function<double(double x, double y)> &height)
{
    GDALAllRegister();
    const QString path = outputDir() + QLatin1Char('/') + name;
    GDALDriver *driver = GetGDALDriverManager()->GetDriverByName("GTiff");
    if (!driver)
        return {};
    constexpr int kWidth = 150;
    constexpr int kHeight = 100;
    GDALDataset *ds =
        driver->Create(path.toUtf8().constData(), kWidth, kHeight, 1, GDT_Float32, nullptr);
    if (!ds)
        return {};
    double transform[6] = {kDemWest, 10.0, 0.0, kDemNorth, 0.0, -10.0};
    ds->SetGeoTransform(transform);
    OGRSpatialReference srs;
    srs.importFromEPSG(3857);
    char *wkt = nullptr;
    srs.exportToWkt(&wkt);
    ds->SetProjection(wkt);
    CPLFree(wkt);
    std::vector<float> heights(std::size_t(kWidth) * kHeight);
    for (int r = 0; r < kHeight; ++r)
        for (int c = 0; c < kWidth; ++c)
            heights[std::size_t(r) * kWidth + c] =
                float(height(kDemWest + 10.0 * (c + 0.5), kDemNorth - 10.0 * (r + 0.5)));
    const CPLErr written = ds->GetRasterBand(1)->RasterIO(
        GF_Write, 0, 0, kWidth, kHeight, heights.data(), kWidth, kHeight, GDT_Float32, 0, 0);
    GDALClose(ds);
    return written == CE_None ? path : QString();
}

/*! \brief A shown project window on scene_network.inp with the 3D Scene. */
struct Harness {
    OpenSWMMVisWorkspace *ws = nullptr;
    SWMMVisProjectWindow *window = nullptr;
    MapCanvas *canvas = nullptr;
    GlobeView *globe = nullptr;

    bool open(const QString &inp = QString())
    {
        ws = OpenSWMMVisWorkspace::newInstance(QString(), nullptr);
        window = new SWMMVisProjectWindow(
            ws, inp.isEmpty() ? fixture(QStringLiteral("scene_network.inp")) : inp, nullptr);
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

    /*!
     * \brief Makes \p dem the active terrain and loads its deepest tiles, as the renderer's frames
     *        would; the camera looks at C2's middle on the ground from \p heading at \p tilt.
     * \return Whether the ray through the view's center meets the ground at \p height, and the
     *         network is built on the loaded ground.
     */
    bool loadTerrain(const QString &dem, double heading, double tilt, double height = kGround)
    {
        auto *ground = new GISRasterLayer(dem, ws);
        ground->setName(QStringLiteral("Ground"));
        canvas->addLayer(ground, false);
        window->setActiveTerrain(ground, false);
        // These cases are about the network at its inverts (P4.7 R17: On surface is the default).
        window->terrainDisplay()->setNetworkPlacement(NetworkPlacement::AtInverts);

        const GeoFrame &frame = *globe->frame();
        SceneCameraModel *camera = globe->camera();
        Vec3d target;
        if (!frame.canvasToWorld(kC2X, kC2Y, height, target))
            return false;
        camera->setMode(SceneCameraModel::Mode::Perspective);
        camera->lookAt(target, 400.0, heading, tilt);

        TerrainTileSource *terrain = globe->terrain();
        if (!QTest::qWaitFor([&] { return terrain->probe().ok; }, 10000))
            return false;
        const int zoom = terrain->maxDataZoom();
        double west = 0.0;
        double north = 0.0;
        double east = 0.0;
        double south = 0.0;
        if (!frame.canvasToGeodetic(kDemWest, kDemNorth, west, north) ||
            !frame.canvasToGeodetic(kDemEast, kDemSouth, east, south))
            return false;
        m_first = TilePyramid::tileAt(west, north, zoom);
        m_last = TilePyramid::tileAt(east, south, zoom);
        m_zoom = zoom;
        const QPointF center(0.5 * camera->view().viewport.width(),
                             0.5 * camera->view().viewport.height());
        const bool loaded = QTest::qWaitFor(
            [&] {
                if (loadDeepestTiles() != 0)
                    return false;
                double x = 0.0;
                double y = 0.0;
                double met = 0.0;
                const std::optional<Vec3d> hit = camera->worldAt(center);
                return hit && frame.worldToCanvas(*hit, x, y, met) && std::abs(met - height) < 0.5;
            },
            20000);
        if (!loaded)
            return false;
        // The network stands on that ground too, built again now that every tile is here: the one
        // from just before the last tile can still be drawn, and picked, at this point.
        const quint64 before = globe->network() ? globe->network()->revision : 0;
        emit window->modelLayer()->rendererChanged();
        return QTest::qWaitFor(
            [&] { return globe->network() && globe->network()->revision > before; }, 5000);
    }
    /*!
     * \brief Loads the DEM's deepest tiles again and waits (5 s at most) until every one is cached:
     *        loads are asynchronous, the renderer's frames evict what they do not draw, and the
     *        view's height field (visiblePixel, the labels) reads only cached tiles.
     * \return How many are still missing.
     */
    int loadDeepestTiles() const
    {
        TerrainTileSource *terrain = globe->terrain();
        int missing = 0;
        (void)QTest::qWaitFor(
            [&] {
                missing = 0;
                for (int x = m_first.x; x <= m_last.x; ++x)
                    for (int y = m_first.y; y <= m_last.y; ++y)
                        if (!terrain->heightTile(TileId{m_zoom, x, y}, true))
                            ++missing;
                terrain->endFrame();
                return missing == 0;
            },
            5000);
        return missing;
    }
    ~Harness()
    {
        delete window;
        delete ws;
    }
    template <class Tool> Tool *tool() const
    {
        const auto keys = window->toolActionKeys();
        for (auto it = keys.cbegin(); it != keys.cend(); ++it)
            if (auto *t = qobject_cast<Tool *>(it.key()))
                return t;
        return nullptr;
    }

private:
    TileId m_first; ///< loadTerrain's north-west deepest tile.
    TileId m_last;  ///< loadTerrain's south-east deepest tile.
    int m_zoom = 0; ///< loadTerrain's deepest zoom.
};

/*! \brief Delivers a left-button mouse event at \p at to \p tool, as a view does. */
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
    case QEvent::MouseButtonDblClick:
        tool->mouseDoubleClickEvent(&event);
        break;
    default:
        break;
    }
}

void click(OpenSWMMVisMapTool *tool, const QPoint &at)
{
    send(tool, QEvent::MouseButtonPress, at);
    send(tool, QEvent::MouseButtonRelease, at);
}

/*! \brief Straight RGBA8, red in the lowest byte (NetworkSegment's colors). */
quint32 pack(const QColor &c)
{
    return quint32(c.red()) | (quint32(c.green()) << 8) | (quint32(c.blue()) << 16) |
           (quint32(c.alpha()) << 24);
}

/*! \brief The color a 2D results item is painted in: a line's pen, a glyph's brush; none hidden. */
QColor paintedColor(const QGraphicsItem *item)
{
    if (!item || !item->isVisible())
        return {};
    if (const auto *path = qgraphicsitem_cast<const QGraphicsPathItem *>(item))
        return path->pen().color();
    if (const auto *shape = dynamic_cast<const QAbstractGraphicsShapeItem *>(item))
        return shape->brush().color();
    return {};
}

QString describe(const QColor &c)
{
    return c.isValid() ? c.name(QColor::HexArgb) : QStringLiteral("nothing");
}

/*!
 * \brief Phase E: scene_network.inp with every one of the 14 symbol kinds near C2's middle, so
 *        each kind's labels paint in the view: IJ1 an inlet junction (a virtual junction carrying
 *        GRATE1 to ST2, which is also the inlet connector) splitting C1 into the streets C1 and C6
 *        (engine rule 623), VJ1 a virtual junction on a second run J2 → VJ1 → DV1, ST2 a storage
 *        unit, DV1 a divider with the weir W1 and the outlet OT1 back to J2, P1 a pump J2 → ST2,
 *        OR1 an orifice ST2 → DV1, S2 a subcatchment south of C2 and G1 the gage with a symbol.
 *        Routed DYNWAVE (a virtual junction asks for it) and O1 keeps C2 as its one link: the
 *        engine accepts and runs the model. (It rejected the first draft with ERROR 619, 629 and
 *        141, and the GUI opened it anyway with the divider at 0,0.) The new node sections go
 *        before [COORDINATES]: the engine reads the sections in file order and its coordinates
 *        handler silently skips a node it has not met (legacy SWMM read them in a second pass).
 */
QString writeStyleMatrixModel()
{
    QFile source(fixture(QStringLiteral("scene_network.inp")));
    if (!source.open(QIODevice::ReadOnly | QIODevice::Text))
        return {};
    QString text = QString::fromUtf8(source.readAll());
    const auto after = [&text](const char *line, const char *added) {
        const QString anchor = QLatin1String(line);
        if (!text.contains(anchor))
            return false;
        text.replace(anchor, anchor + QLatin1Char('\n') + QLatin1String(added));
        return true;
    };
    if (!after(
            "SU1 11 3 0 FUNCTIONAL 1000 0 0 0 0",
            "ST2 9 3 0 FUNCTIONAL 1000 0 0 0 0\n"
            "\n[DIVIDERS]\n;;Name Elev DivLink Type Qmin Ymax Y0 Ysur Apond\n"
            "DV1 9 OT1 CUTOFF 5 10 0 0 0\n"
            "\n[VIRTUAL_JUNCTIONS]\n;;Name Elev MaxDepth\nVJ1 8.5 3\n"
            "\n[INLET_JUNCTIONS]\n;;Name Elev MaxDepth Inlet CaptureNode\nIJ1 9.5 3 GRATE1 ST2") ||
        !after("C3 SU1 J1 100 0.013 0 0 0 0",
               "C4 J2 VJ1 110 0.013 0 0 0 0\nC5 VJ1 DV1 110 0.013 0 0 0 0\n"
               "C6 IJ1 J2 100 0.013 0 0 0 0") ||
        !after("C3 CIRCULAR 1 0 0 0 1",
               "C4 CIRCULAR 1 0 0 0 1\nC5 CIRCULAR 1 0 0 0 1\nOR1 CIRCULAR 0.5 0 0 0\n"
               "W1 RECT_OPEN 2 3 0 0") ||
        !after("S1 G1 J1 2 50 150 0.5 0", "S2 G1 J2 2 50 150 0.5 0") ||
        !after("S1 0.01 0.1 0.05 0.05 25 OUTLET", "S2 0.01 0.1 0.05 0.05 25 OUTLET") ||
        !after("S1 3.0 0.5 4 7 0", "S2 3.0 0.5 4 7 0") ||
        !after("SU1 1161000 7430150",
               "ST2 1161350 7430080\nDV1 1161450 7430080\nVJ1 1161400 7429950\n"
               "IJ1 1161200 7430000") ||
        !after("S1 1160800 7429950",
               "S2 1161350 7429880\nS2 1161450 7429880\nS2 1161450 7429940\nS2 1161350 7429940"))
        return {};
    if (!text.contains(QLatin1String("C1 CIRCULAR 1 0 0 0 1")) ||
        !text.contains(QLatin1String("C1 J1 J2 200 0.013 0 0 0 0")) ||
        !text.contains(QLatin1String("FLOW_ROUTING KINWAVE")))
        return {};
    text.replace(QLatin1String("FLOW_ROUTING KINWAVE"), QLatin1String("FLOW_ROUTING DYNWAVE"));
    // The engine writes subcatchment results only when [REPORT] asks for them.
    text.replace(QLatin1String("[REPORT]\n"), QLatin1String("[REPORT]\nSUBCATCHMENTS ALL\n"));
    text.replace(QLatin1String("C1 CIRCULAR 1 0 0 0 1"),
                 QLatin1String("C1 STREET ST1 0 0 0 1\nC6 STREET ST1 0 0 0 1"));
    text.replace(QLatin1String("C1 J1 J2 200 0.013 0 0 0 0"),
                 QLatin1String("C1 J1 IJ1 100 0.013 0 0 0 0"));
    text += QLatin1String(
        "\n[PUMPS]\n;;Name From To Curve Status Startup Shutoff\nP1 J2 ST2 PC1 ON 0 0\n"
        "\n[ORIFICES]\n;;Name From To Type Offset Qcoeff Gated CloseTime\n"
        "OR1 ST2 DV1 SIDE 0 0.65 NO 0\n"
        "\n[WEIRS]\n;;Name From To Type CrestHt Qcoeff Gated EndCon EndCoeff\n"
        "W1 DV1 J2 TRANSVERSE 0 3.33 NO 0 0\n"
        "\n[OUTLETS]\n;;Name From To Offset Type QTable/Qcoeff Qexpon Gated\n"
        "OT1 DV1 J2 0 FUNCTIONAL/DEPTH 1.0 0.5 NO\n"
        "\n[CURVES]\n;;Name Type X Y\nPC1 PUMP4 0 0\nPC1 5 10\n"
        "\n[STREETS]\n;;Name Tcrown Hcurb Sx nRoad a W Sides Tback Sback nBack\n"
        "ST1 6 0.15 4 0.016 0 0 1 0 0 0\n"
        "\n[INLETS]\n;;Name Type Params\nGRATE1 GRATE 0.6 0.6 P_BAR-50\n"
        "\n[SYMBOLS]\n;;Gage X Y\nG1 1161450 7429930\n");
    const QString path = outputDir() + QStringLiteral("/style_matrix.inp");
    QFile out(path);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate))
        return {};
    out.write(text.toUtf8());
    return path;
}

/*! \brief FNV-1a over 64-bit words. */
struct Fnv {
    quint64 h = 1469598103934665603ull;
    void mix(quint64 v) { h = (h ^ v) * 1099511628211ull; }
    template <class T> void mixBytes(const std::vector<T> &items)
    {
        mix(quint64(items.size()));
        if (!items.empty())
            mix(quint64(qHashBits(items.data(), items.size() * sizeof(T))));
    }
};

/*! \brief Everything the network pass uploads: every instance, its feature, and the placement. */
quint64 hashOf(const NetworkSnapshot &network)
{
    Fnv f;
    for (const NetworkChunk &chunk : network.chunks) {
        f.mixBytes(chunk.segments);
        f.mixBytes(chunk.segmentFeatures);
        f.mixBytes(chunk.markers);
        f.mixBytes(chunk.markerFeatures);
        f.mixBytes(chunk.arrows);
    }
    for (const NetworkFeature &feature : network.features) {
        f.mix(quint64(feature.kind));
        f.mix(quint64(quint32(feature.index)));
    }
    f.mix(quint64(network.elevated) | (quint64(network.onTop) << 1));
    return f.h;
}

/*! \brief The overlay's pixels (the model's labels, P4.3), as the label test reads them. */
quint64 hashOfLabels(SceneOverlayWidget *overlay)
{
    QImage image(overlay->size(), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    overlay->render(&image, QPoint(), QRegion(), QWidget::DrawChildren);
    return quint64(qHashBits(image.constBits(), std::size_t(image.sizeInBytes())));
}

/*!
 * \brief W (owner 2026-12-10): the subcatchments' ground decal as the view holds it: its cells'
 *        colors and strokes over its geometry's size; 0 without a decal.
 */
quint64 hashOfCatchments(const GlobeView &globe)
{
    const std::shared_ptr<const CatchmentDecal> decal = globe.catchments();
    const std::shared_ptr<const MeshColorsSnapshot> colors = globe.catchmentColors();
    if (!decal || !decal->mesh || !colors)
        return 0;
    quint64 hash = 1469598103934665603ull ^ quint64(decal->mesh->vertexCount());
    for (quint32 color : colors->colors)
        hash = (hash ^ color) * 1099511628211ull;
    hash = (hash ^ quint64(qRound(colors->edgeWidth * 16.0) + 1024)) * 1099511628211ull;
    hash = (hash ^ quint64(colors->edgeColor.rgba())) * 1099511628211ull;
    for (quint32 color : colors->edgeColors)
        hash = (hash ^ color) * 1099511628211ull;
    for (float width : colors->edgeWidths)
        hash = (hash ^ quint64(qRound(width * 16.0f) + 1024)) * 1099511628211ull;
    return hash;
}

/*!
 * \brief Phase E: why a symbol property has no 3D meaning for a kind with \p traits; empty when
 *        a change to it must reach the 3D view.
 */
QString allowedReason(const SwmmElementSymbolAdapter::KindTraits &traits, const QString &name)
{
    const bool pointKind = traits.size && !traits.sizeIsLineWidth;
    if (name == QLatin1String("fillColor") && !traits.fill)
        return QStringLiteral("the kind's pen is the preferences' (KindTraits.fill)");
    if ((name == QLatin1String("outlineColor") && !traits.outlineColor) ||
        (name == QLatin1String("outlineWidth") && !traits.outlineWidth))
        return QStringLiteral("a line kind has no outline (KindTraits)");
    if (name == QLatin1String("size") && !traits.size)
        return QStringLiteral("an area, outlet or connector has no size (KindTraits.size)");
    if (name == QLatin1String("markerShape") && !pointKind)
        return QStringLiteral("a line or area has no marker shape");
    if ((name == QLatin1String("showLabel") || name.startsWith(QLatin1String("label"))) &&
        !traits.labels)
        return QStringLiteral("no labels of its own: follows Junctions or has no features");
    if ((name == QLatin1String("showArrows") || name.startsWith(QLatin1String("arrow"))) &&
        !traits.arrows)
        return QStringLiteral("flow arrows are a link's (KindTraits.arrows)");
    if ((name == QLatin1String("showGroundMarker") || name.startsWith(QLatin1String("ground"))) &&
        !traits.groundMarker)
        return QStringLiteral("no ground marker: not a node kind (R39)");
    if (name.startsWith(QLatin1String("body")) && !traits.body)
        return QStringLiteral("the 3D body's size and color are a storage unit's (T1)");
    if (name.startsWith(QLatin1String("extrusion")))
        return traits.extrusion
                   ? QStringLiteral("the Subcatchments' extrusion pass (test_scene_extrusion)")
                   : QStringLiteral("no extrusion: not an area (KindTraits.extrusion)");
    return {};
}

/*! \brief Phase E: values for \p property unlike \p current, the kind a user would set. */
QVariantList nudgesFor(const QMetaProperty &property, const QVariant &current)
{
    QVariantList out;
    // PF9: a cap is flat, square or round (the generic enum nudge below is none of them); a custom
    // dash list is 1 to 4 dash and gap pairs.
    if (property.metaType() == QMetaType::fromType<Qt::PenCapStyle>()) {
        for (const Qt::PenCapStyle cap : {Qt::FlatCap, Qt::SquareCap})
            if (int(cap) != current.toInt())
                out << QVariant::fromValue(cap);
        return out;
    }
    if (property.metaType() == QMetaType::fromType<QList<qreal>>()) {
        out << QVariant::fromValue(QList<qreal>{3.0, 1.0, 1.0, 1.0});
        return out;
    }
    if (property.isEnumType()) {
        const int value = current.toInt();
        out << (value == 1 ? 2 : 1); // MarkerShape: Square, else Triangle
        return out;
    }
    switch (property.metaType().id()) {
    case QMetaType::Bool:
        out << !current.toBool();
        break;
    case QMetaType::Int:
        out << (current.toInt() == 0 ? 1 : 0);
        break;
    case QMetaType::Double: {
        const double v = current.toDouble();
        for (double candidate : {v + 3.0, 0.5 * v + 0.25, 0.6})
            if (!qFuzzyCompare(candidate, v))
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
    case QMetaType::QFont: {
        QFont bigger = current.value<QFont>();
        bigger.setPointSizeF((bigger.pointSizeF() > 0.0 ? bigger.pointSizeF() : 12.0) + 4.0);
        QFont bold = current.value<QFont>();
        bold.setBold(!bold.bold());
        out << QVariant::fromValue(bigger) << QVariant::fromValue(bold);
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

QString describe(const QVariant &value)
{
    switch (value.metaType().id()) {
    case QMetaType::QColor:
        return value.value<QColor>().name(QColor::HexArgb);
    case QMetaType::QFont: {
        const QFont font = value.value<QFont>();
        return QStringLiteral("%1 %2pt%3")
            .arg(font.family())
            .arg(font.pointSizeF())
            .arg(font.bold() ? QStringLiteral(" bold") : QString());
    }
    case QMetaType::Double:
        return QString::number(value.toDouble());
    default:
        return value.toString();
    }
}

} // namespace

class TestGlobeNetworkView : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    void buriedPipeIsPickedThroughTheTerrain();
    void labelsStandOverTheirAnchors();
    void editsInThe3DViewMatch2D();
    void editingToolsOfferPlanLock();
    void resultColorsMatch2D();
    void resultRowStylesReachThe3DView();
    void resultsShowWithTheModelHidden();
    void resultsOnlySelectionShowsIn3D();
    void resultRowLabelsReachThe3DView();
    void resultRowColorsReachTheDrape();
    void zoomInThenSelectInThe3DView();
    void placementRebuildsTheNetwork();
    void theNetworkStandsOnTheDatumWithoutATerrain();
    void aLineModelTakesItsDatumFromTheTerrain();
    void theTerrainTakesOverTheDatum();
    void theSurfaceComboForcesTheKind();
    void theMeshBedIsTheSurfaceWithoutATerrain();
    void aMeshBelowTheInvertsSetsTheDatum();
    void aMeshOnTheGroundIsDrawnAsGeometry();
    void aClickOnThePipeSelectsThePipe();
    void identifyNamesThePipeUnderThePixel();
    void aClickOnTheStoragePrismSelectsTheStorage();
    void lightingFollowsThePreferences();
    void profilePicksShowInThe3DView();
    void surchargeConesFollowTheResults();
    void pipeFullnessFollowsTheResults();
    void extrusionFollowsTheProjectView();
    void groundMarkerEditsReachTheViewWithResults();
    void resultRowStrokesMatch2D();
    void lineRowEditorEditsTheStroke();
    void everyStylePropertyReachesThe3DView_data();
    void everyStylePropertyReachesThe3DView();
    void everyResultRowPropertyReachesThe3DView_data();
    void everyResultRowPropertyReachesThe3DView();
    void aSymbolEditRepaintsOnlyTheDrapeItChanges();
    void resultChannelsReachThe3DView();
    void zoomCommandsFrameTheView();
    void theProfileZoomsTheView();
    void zoomToAnObjectMovesIn_data();
    void zoomToAnObjectMovesIn();
    void aRightClickOpensTheObjectMenu();
    void gisLayerFollowsItsLayerInThe3DView();
    void gisPointsFollowTheTerrain();
};

void TestGlobeNetworkView::initTestCase()
{
    QCoreApplication::setOrganizationName(QStringLiteral("OpenSWMMGlobeNetworkViewTests"));
    QCoreApplication::setApplicationName(QStringLiteral("GlobeNetworkView"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                       QStringLiteral(SWMMVIS_GLOBE_TEST_OUTPUT) + QStringLiteral("/settings"));
    QSettings().clear();
}

void TestGlobeNetworkView::buriedPipeIsPickedThroughTheTerrain()
{
    Harness h;
    QVERIFY(h.open());
    const QString dem =
        writeGround(QStringLiteral("ground_3857.tif"), [](double, double) { return kGround; });
    QVERIFY(!dem.isEmpty());
    QVERIFY2(h.loadTerrain(dem, 0.0, 45.0), "the DEM never reached the 3D view");
    const GeoFrame &frame = *h.globe->frame();
    SceneCameraModel *camera = h.globe->camera();

    Vec3d pipe;
    QVERIFY(frame.canvasToWorld(kC2X, kC2Y, kC2Axis, pipe));
    const std::optional<QPointF> pixel = camera->view().pixelAt(pipe);
    QVERIFY(pixel);
    const int px = int(std::lround(pixel->x()));
    const int py = int(std::lround(pixel->y()));
    QVERIFY(h.globe->rect().contains(px, py));

    // The terrain under the pixel is well south of the pipe (the ray meets the ground 21 m
    // above C2, toward the eye), so landing on C2's line is the pick, not the terrain.
    double mapX = 0.0;
    double mapY = 0.0;
    const bool onPipe = QTest::qWaitFor(
        [&] {
            h.globe->toMapCoords(px, py, mapX, mapY);
            return std::abs(mapY - kC2Y) < 0.05;
        },
        5000);
    QVERIFY2(onPipe, qPrintable(QStringLiteral("(%1, %2) is %3 from C2's line")
                                    .arg(mapX, 0, 'f', 2)
                                    .arg(mapY, 0, 'f', 2)
                                    .arg(std::abs(mapY - kC2Y), 0, 'f', 2)));
    QVERIFY2(std::abs(mapX - kC2X) < 2.0,
             qPrintable(QStringLiteral("%1 from C2's middle").arg(mapX - kC2X)));
}

void TestGlobeNetworkView::labelsStandOverTheirAnchors()
{
    Harness h;
    QVERIFY(h.open());
    const QString dem = writeGround(QStringLiteral("ridge_3857.tif"), [](double, double y) {
        return y > kRidgeSouth && y < kRidgeNorth ? kRidge : kGround;
    });
    QVERIFY(!dem.isEmpty());
    // From the north, 5 degrees over the ground: the ridge lies beyond the nodes.
    QVERIFY2(h.loadTerrain(dem, 180.0, 85.0), "the DEM never reached the 3D view");
    SWMMModelLayer *model = h.window->modelLayer();
    model->setShowLabels(true);
    const GeoFrame &frame = *h.globe->frame();
    SceneCameraModel *camera = h.globe->camera();
    SceneOverlayWidget *overlay = h.globe->sceneOverlay();
    QVERIFY(overlay);

    struct Anchor {
        const char *name;
        double x;
    };
    const Anchor anchors[] = {{"J2", kJ2X}, {"O1", kO1X}, {"C2", kC2X}};
    // The label pixels the overlay paints in each anchor's label box.
    const auto inked = [&](const Anchor &anchor) {
        QImage image(overlay->size(), QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        overlay->render(&image, QPoint(), QRegion(), QWidget::DrawChildren);
        Vec3d world;
        if (!frame.canvasToWorld(anchor.x, kC2Y, kGround, world))
            return -1;
        const std::optional<QPointF> pixel = camera->view().pixelAt(world);
        if (!pixel)
            return -1;
        const OpenSWMM::Render::LabelConfig &cfg = model->labelConfig();
        const QFontMetricsF metrics(cfg.effectiveFont());
        const QSizeF size(metrics.horizontalAdvance(QString::fromLatin1(anchor.name)),
                          metrics.height());
        const QRect box = OpenSWMM::Render::LabelPainter::labelRect(cfg, *pixel, size)
                              .toAlignedRect()
                              .intersected(image.rect());
        int count = 0;
        for (int y = box.top(); y <= box.bottom(); ++y)
            for (int x = box.left(); x <= box.right(); ++x)
                if (qAlpha(image.pixel(x, y)) > 64)
                    ++count;
        return count;
    };
    for (const Anchor &anchor : anchors)
        QVERIFY2(inked(anchor) > 3, qPrintable(QStringLiteral("%1's label is not painted from the "
                                                              "north")
                                                   .arg(QLatin1String(anchor.name))));

    // From the south the ridge hides every anchor.
    Vec3d target;
    QVERIFY(frame.canvasToWorld(kC2X, kC2Y, kGround, target));
    camera->lookAt(target, 400.0, 0.0, 85.0);
    for (const Anchor &anchor : anchors)
        QVERIFY2(inked(anchor) == 0,
                 qPrintable(QStringLiteral("%1's label is painted through the ridge")
                                .arg(QLatin1String(anchor.name))));

    // Labels off: none from the north.
    camera->lookAt(target, 400.0, 180.0, 85.0);
    model->setShowLabels(false);
    for (const Anchor &anchor : anchors)
        QVERIFY2(inked(anchor) == 0, qPrintable(QStringLiteral("%1's label is painted with labels "
                                                               "off")
                                                    .arg(QLatin1String(anchor.name))));
}

void TestGlobeNetworkView::editsInThe3DViewMatch2D()
{
    Harness h;
    QVERIFY(h.open());
    SWMMModelLayer *model = h.window->modelLayer();
    MapUndoStack *undo = h.canvas->undoStack();
    QVERIFY(undo);
    h.window->setEditSessionActive(true);
    OpenSWMMVisMapToolAddNode *add = h.window->addNodeTools().first();
    auto *select = h.tool<OpenSWMMVisMapToolSelect>();
    QVERIFY(add && select);
    const int j2 = model->nodeIndex(QStringLiteral("J2"));
    const int c2 = model->linkIndex(QStringLiteral("C2"));
    QVERIFY(j2 >= 0 && c2 >= 0);
    double j2X = 0.0;
    double j2Y = 0.0;
    QVERIFY(model->cachedNodeCoord(j2, &j2X, &j2Y));
    const double c2Before = model->engineLinkLength(c2);

    struct Edit {
        QString text;
        QPointF at;
        double c2Length = 0.0;
    };
    // Add a junction with a click at \p pixel; undone after.
    const auto addAt = [&](const QPoint &pixel) {
        h.canvas->setActiveTool(add);
        QSignalSpy added(add, &OpenSWMMVisMapToolAddNode::nodeAdded);
        click(add, pixel);
        Edit edit;
        if (added.count() == 1) {
            edit.text = undo->undoText();
            edit.at = QPointF(added.at(0).at(2).toDouble(), added.at(0).at(3).toDouble());
            undo->undo();
        }
        return edit;
    };
    // Select J2, double-click it for its edit handle, drag the handle from \p from to \p to; undone
    // after.
    const auto moveJ2 = [&](const QPoint &from, const QPoint &to) {
        h.canvas->setActiveTool(select);
        const int before = undo->index();
        click(select, from);
        send(select, QEvent::MouseButtonDblClick, from);
        send(select, QEvent::MouseButtonRelease, from);
        send(select, QEvent::MouseButtonPress, from);
        send(select, QEvent::MouseMove, (from + to) / 2);
        send(select, QEvent::MouseMove, to);
        send(select, QEvent::MouseButtonRelease, to);
        Edit edit;
        if (undo->index() == before + 1) {
            edit.text = undo->undoText();
            double x = 0.0;
            double y = 0.0;
            model->cachedNodeCoord(j2, &x, &y);
            edit.at = QPointF(x, y);
            edit.c2Length = model->engineLinkLength(c2);
            undo->undo();
        }
        h.canvas->setActiveTool(add); // ends the edit handle
        return edit;
    };

    // 2D: the free spot's pixel, and the point it maps back to (the point both views click).
    h.window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Canvas2D);
    QTest::qWait(50);
    int fx = 0;
    int fy = 0;
    h.canvas->toPixelCoords(kFreeX, kFreeY, fx, fy);
    double freeX = 0.0;
    double freeY = 0.0;
    h.canvas->toMapCoords(fx, fy, freeX, freeY);
    QVERIFY(std::hypot(freeX - kFreeX, freeY - kFreeY) < 5.0);
    int jx = 0;
    int jy = 0;
    h.canvas->toPixelCoords(j2X, j2Y, jx, jy);
    const Edit added2D = addAt(QPoint(fx, fy));
    const Edit moved2D = moveJ2(QPoint(jx, jy), QPoint(fx, fy));
    QVERIFY2(!added2D.text.isEmpty(), "no node added in 2D");
    QVERIFY2(!moved2D.text.isEmpty(), "J2 not moved in 2D");
    QVERIFY(std::hypot(added2D.at.x() - freeX, added2D.at.y() - freeY) < 1e-3);
    QVERIFY(std::abs(moved2D.c2Length - c2Before) > 1.0); // auto length followed the move

    // 3D plan view on the same point: an even viewport puts it on the center pixel exactly.
    h.window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Scene3D);
    QTest::qWait(50);
    SceneCameraModel *camera = h.globe->camera();
    const QSize size = camera->view().viewport;
    camera->setViewportSize(
        QSize(size.width() - size.width() % 2, size.height() - size.height() % 2));
    Vec3d target;
    QVERIFY(h.globe->frame()->canvasToWorld(freeX, freeY, 0.0, target));
    camera->setMode(SceneCameraModel::Mode::Plan);
    camera->lookAt(target, 600.0, 0.0, 0.0);
    const QPoint center(camera->view().viewport.width() / 2, camera->view().viewport.height() / 2);
    h.globe->toPixelCoords(j2X, j2Y, jx, jy);
    const Edit added3D = addAt(center);
    const Edit moved3D = moveJ2(QPoint(jx, jy), center);

    QCOMPARE(added3D.text, added2D.text);
    QVERIFY2(std::hypot(added3D.at.x() - added2D.at.x(), added3D.at.y() - added2D.at.y()) < 1e-3,
             qPrintable(QStringLiteral("added at (%1, %2) in 3D, (%3, %4) in 2D")
                            .arg(added3D.at.x(), 0, 'f', 4)
                            .arg(added3D.at.y(), 0, 'f', 4)
                            .arg(added2D.at.x(), 0, 'f', 4)
                            .arg(added2D.at.y(), 0, 'f', 4)));
    QCOMPARE(moved3D.text, moved2D.text);
    QVERIFY2(std::hypot(moved3D.at.x() - moved2D.at.x(), moved3D.at.y() - moved2D.at.y()) < 1e-3,
             qPrintable(QStringLiteral("J2 moved to (%1, %2) in 3D, (%3, %4) in 2D")
                            .arg(moved3D.at.x(), 0, 'f', 4)
                            .arg(moved3D.at.y(), 0, 'f', 4)
                            .arg(moved2D.at.x(), 0, 'f', 4)
                            .arg(moved2D.at.y(), 0, 'f', 4)));
    QVERIFY2(std::abs(moved3D.c2Length - moved2D.c2Length) < 1e-6,
             qPrintable(QStringLiteral("C2 is %1 long after the 3D move, %2 after the 2D one")
                            .arg(moved3D.c2Length)
                            .arg(moved2D.c2Length)));
}

void TestGlobeNetworkView::editingToolsOfferPlanLock()
{
    Harness h;
    QVERIFY(h.open());
    PreferencesManager *prefs = PreferencesManager::instance();
    prefs->setLockPlanWhileEditing(false);
    h.window->setEditSessionActive(true);
    SceneCameraModel *camera = h.globe->camera();
    camera->setMode(SceneCameraModel::Mode::Perspective);
    QVERIFY(!camera->isPlanLocked());
    openswmmvis::ui::PlanLockChip *chip = h.globe->planLockChip();
    QVERIFY(chip);
    auto *pan = h.tool<OpenSWMMVisMapToolPan>();
    OpenSWMMVisMapToolAddNode *add = h.window->addNodeTools().first();
    QVERIFY(pan && add);

    // Pan moves no geometry: no offer.
    h.canvas->setActiveTool(pan);
    QVERIFY(!chip->isVisible());
    // Add Node does: the chip offers the lock, and a click takes it.
    h.canvas->setActiveTool(add);
    QVERIFY(chip->isVisible());
    QVERIFY(chip->isOffered());
    QCOMPARE(chip->label(), QStringLiteral("Lock plan view for editing?"));
    chip->click();
    QVERIFY(QTest::qWaitFor([&] { return camera->isPlanLocked(); }, 5000));
    QVERIFY(!chip->isOffered());
    QCOMPARE(chip->label(), QStringLiteral("Plan view locked · grid north"));
    // Once per activation: unlocked again, the same activation offers nothing.
    camera->setPlanLocked(false);
    QVERIFY(!chip->isVisible());
    // Another activation offers again; leaving the tool takes the offer away.
    h.canvas->setActiveTool(pan);
    h.canvas->setActiveTool(add);
    QVERIFY(chip->isOffered());
    h.canvas->setActiveTool(pan);
    QVERIFY(!chip->isVisible());

    // With the preference, an editing tool locks plan view at once.
    prefs->setLockPlanWhileEditing(true);
    h.canvas->setActiveTool(add);
    QVERIFY(QTest::qWaitFor([&] { return camera->isPlanLocked(); }, 5000));
    QVERIFY(!chip->isOffered());
    prefs->setLockPlanWhileEditing(false);
    camera->setPlanLocked(false);
}

void TestGlobeNetworkView::resultColorsMatch2D()
{
    // A run of the fixture: rain on S1 peaks at 0:05 and drains through J1, C1, J2 and C2 to O1.
    const QString folder = outputDir() + QStringLiteral("/results");
    QVERIFY(QDir().mkpath(folder));
    const QString inp = folder + QStringLiteral("/scene_network.inp");
    QFile::remove(inp);
    QVERIFY(QFile::copy(fixture(QStringLiteral("scene_network.inp")), inp));
    const QString out = folder + QStringLiteral("/scene_network.out");
    QCOMPARE(swmm_engine_run(inp.toUtf8().constData(),
                             (folder + QStringLiteral("/scene_network.rpt")).toUtf8().constData(),
                             out.toUtf8().constData(), nullptr),
             0);

    Harness h;
    QVERIFY(h.open());
    SWMMModelLayer *model = h.window->modelLayer();
    auto *results = new SWMMResultsLayer(out, model, h.ws);
    QList<QString> warnings, errors;
    QVERIFY2(results->openResults(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    QVERIFY(results->totalTimeSteps() >= 10);
    h.canvas->addLayer(results, true);

    struct Kind {
        SWMMModelLayer::Category category;
        NetworkFeature::Kind kind;
    };
    // C1: the rain gage row has no result feed, so 2D paints every gage in the row's color.
    const Kind kinds[] = {{SWMMModelLayer::CatJunctions, NetworkFeature::Node},
                          {SWMMModelLayer::CatOutfalls, NetworkFeature::Node},
                          {SWMMModelLayer::CatStorage, NetworkFeature::Node},
                          {SWMMModelLayer::CatConduits, NetworkFeature::Link},
                          {SWMMModelLayer::CatRainGages, NetworkFeature::Gage}};
    // Whether the 3D network has this step's 2D colors; \p why says where it does not.
    const auto matches = [&](QString &why) {
        const std::shared_ptr<const NetworkSnapshot> network = h.globe->network();
        const std::shared_ptr<const ResultColorsSnapshot> colors = h.globe->resultColors();
        if (!network || !colors || colors->networkRevision != network->revision ||
            colors->colors.size() != network->features.size()) {
            why = QStringLiteral("no result colors for the shown network");
            return false;
        }
        QGraphicsScene scene;
        results->populateScene(&scene, MapExtent(), nullptr);
        bool same = true;
        for (const Kind &kind : kinds) {
            const QVector<QColor> shown = results->displayedColors(kind.category);
            const QVector<QGraphicsItem *> items = results->m_itemByFeature[int(kind.category)];
            for (int row = 0; same && row < model->categoryCount(kind.category); ++row) {
                const QString name = model->objectNameAt(kind.category, row);
                const QColor in2D = paintedColor(items.value(row));
                const QColor resolved = shown.value(row);
                if (in2D.isValid() != resolved.isValid() ||
                    (in2D.isValid() && in2D.rgba() != resolved.rgba())) {
                    why = QStringLiteral("%1: 2D paints %2, displayedColors gives %3")
                              .arg(name, describe(in2D), describe(resolved));
                    same = false;
                    break;
                }
                const int soa = model->soaIndexAt(kind.category, row);
                int feature = -1;
                for (std::size_t f = 0; f < network->features.size(); ++f)
                    if (network->features[f].kind == kind.kind && network->features[f].index == soa)
                        feature = int(f);
                const quint32 expected = in2D.isValid() ? pack(in2D) : 0u;
                if (feature < 0 || colors->colors[std::size_t(feature)] != expected) {
                    why = QStringLiteral("%1: the 3D network has %2, 2D paints %3")
                              .arg(name,
                                   feature < 0
                                       ? QStringLiteral("no feature")
                                       : QString::number(colors->colors[std::size_t(feature)], 16),
                                   describe(in2D));
                    same = false;
                }
            }
        }
        results->depopulateScene(&scene);
        return same;
    };

    QString why;
    results->setCurrentTimeStep(0);
    QVERIFY2(results->displayedColors(SWMMModelLayer::CatRainGages).value(0).isValid(),
             "the rain gage row paints no gage");
    QVERIFY2(QTest::qWaitFor([&] { return matches(why); }, 5000), qPrintable(why));
    const quint64 networkRevision = h.globe->network()->revision;
    const std::vector<quint32> first = h.globe->resultColors()->colors;
    // A later step recolors the network; the network is not rebuilt.
    bool changed = false;
    for (int step = 1; step < results->totalTimeSteps() && !changed; ++step) {
        results->setCurrentTimeStep(step);
        QVERIFY2(QTest::qWaitFor([&] { return matches(why); }, 5000),
                 qPrintable(QStringLiteral("step %1: %2").arg(step).arg(why)));
        changed = h.globe->resultColors()->colors != first;
    }
    QVERIFY2(changed, "no step changed the network's result colors");
    QCOMPARE(h.globe->network()->revision, networkRevision);

    // Hidden, the results layer colors nothing.
    results->setVisible(false);
    QVERIFY(QTest::qWaitFor([&] { return !h.globe->resultColors(); }, 5000));
}

void TestGlobeNetworkView::resultRowStylesReachThe3DView()
{
    // C2: a shown results row's static style replaces its kind's in the 3D network, as the 2D
    // results layer paints its items over the model's: the Junctions row's marker size and shape,
    // the Conduits row's line width and dash, its own flow arrowheads beside the model's, and its
    // dot in the line's place when it is not drawn as a line. A hidden row gives the model's back.
    const QString folder = outputDir() + QStringLiteral("/row-styles");
    QVERIFY(QDir().mkpath(folder));
    const QString inp = folder + QStringLiteral("/scene_network.inp");
    QFile::remove(inp);
    QVERIFY(QFile::copy(fixture(QStringLiteral("scene_network.inp")), inp));
    const QString out = folder + QStringLiteral("/scene_network.out");
    QCOMPARE(swmm_engine_run(inp.toUtf8().constData(),
                             (folder + QStringLiteral("/scene_network.rpt")).toUtf8().constData(),
                             out.toUtf8().constData(), nullptr),
             0);

    Harness h;
    QVERIFY(h.open());
    SWMMModelLayer *model = h.window->modelLayer();
    auto *results = new SWMMResultsLayer(out, model, h.ws);
    QList<QString> warnings, errors;
    QVERIFY2(results->openResults(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    h.canvas->addLayer(results, true);
    using OpenSWMM::Render::FeatureSublayer;
    using OpenSWMM::Render::LineFeatureSublayerStyle;
    using OpenSWMM::Render::MarkerShape;
    using OpenSWMM::Render::PointFeatureSublayerStyle;
    FeatureSublayer *junctions = results->featureSublayer(SWMMModelLayer::CatJunctions);
    FeatureSublayer *conduits = results->featureSublayer(SWMMModelLayer::CatConduits);
    QVERIFY(junctions && junctions->pointStyle() && conduits && conduits->lineStyle());
    PointFeatureSublayerStyle *points = junctions->pointStyle();
    LineFeatureSublayerStyle *lines = conduits->lineStyle();
    junctions->setVisible(true);
    conduits->setVisible(true);

    const auto soaOf = [&](const char *name) {
        SWMMModelLayer::Category category = SWMMModelLayer::CatJunctions;
        int row = -1;
        return model->findObjectLocation(QLatin1String(name), &category, &row)
                   ? model->soaIndexAt(category, row)
                   : -1;
    };
    const int j2 = soaOf("J2");
    const int c2 = soaOf("C2");
    QVERIFY(j2 >= 0 && c2 >= 0);
    // The shown network's feature entries of a kind and index, in table order.
    const auto featuresOf = [&](NetworkFeature::Kind kind, int index) {
        std::vector<quint32> found;
        const std::shared_ptr<const NetworkSnapshot> network = h.globe->network();
        for (std::size_t f = 0; network && f < network->features.size(); ++f)
            if (network->features[f].kind == kind && network->features[f].index == index)
                found.push_back(quint32(f));
        return found;
    };
    const auto markersOf = [&](quint32 feature) {
        std::vector<NetworkMarker> found;
        for (const NetworkChunk &chunk : h.globe->network()->chunks)
            for (std::size_t m = 0; m < chunk.markers.size(); ++m)
                if (chunk.markerFeatures[m] == feature)
                    found.push_back(chunk.markers[m]);
        return found;
    };
    const auto segmentsOf = [&](quint32 feature) {
        std::vector<NetworkSegment> found;
        for (const NetworkChunk &chunk : h.globe->network()->chunks)
            for (std::size_t i = 0; i < chunk.segments.size(); ++i)
                if (chunk.segmentFeatures[i] == feature)
                    found.push_back(chunk.segments[i]);
        return found;
    };
    const auto arrows = [&] {
        std::vector<NetworkArrow> found;
        for (const NetworkChunk &chunk : h.globe->network()->chunks)
            found.insert(found.end(), chunk.arrows.begin(), chunk.arrows.end());
        return found;
    };
    // J2's glyph (not R39's ring on the ground).
    const auto glyphOf = [&](int node) -> std::optional<NetworkMarker> {
        for (const quint32 feature : featuresOf(NetworkFeature::Node, node))
            for (const NetworkMarker &marker : markersOf(feature))
                if (marker.ground == 0.0f)
                    return marker;
        return std::nullopt;
    };
    const auto c2Segments = [&] {
        std::vector<NetworkSegment> found;
        for (const quint32 feature : featuresOf(NetworkFeature::Link, c2)) {
            const std::vector<NetworkSegment> part = segmentsOf(feature);
            found.insert(found.end(), part.begin(), part.end());
        }
        return found;
    };
    // Waits for the rebuild \p edit announces (the globe listens to the rows).
    const auto rebuildAfter = [&](const std::function<void()> &edit) {
        const std::shared_ptr<const NetworkSnapshot> before = h.globe->network();
        const quint64 revision = before ? before->revision : 0;
        edit();
        return QTest::qWaitFor(
            [&] {
                const std::shared_ptr<const NetworkSnapshot> now = h.globe->network();
                return now && now->revision != revision;
            },
            3000);
    };
    QTRY_VERIFY(h.globe->network() && glyphOf(j2) && !c2Segments().empty());
    const float modelSize = glyphOf(j2)->size;
    const float modelWidth = c2Segments().front().width;
    const std::size_t modelArrows = arrows().size();
    QVERIFY(!qFuzzyCompare(modelSize, 13.0f) && !qFuzzyCompare(modelWidth, 6.0f));

    // The Junctions row's marker size and shape; hidden, the model's size comes back.
    QVERIFY2(rebuildAfter([&] {
                 points->setMarkerSizePx(13.0);
                 points->setShape(PointFeatureSublayerStyle::Square);
             }),
             "the row's style edit rebuilt no network");
    QCOMPARE(glyphOf(j2)->size, 13.0f);
    QCOMPARE(int(glyphOf(j2)->shape), int(MarkerShape::Square));
    QVERIFY2(rebuildAfter([&] { junctions->setVisible(false); }),
             "hiding the row rebuilt no network");
    QCOMPARE(glyphOf(j2)->size, modelSize);

    // The Conduits row's width and dash: a 3 px pen is 6 logical pixels, Qt's {4, 2} dashes
    // (PF8: pattern 2) 6 widths long.
    QVERIFY(rebuildAfter([&] {
        lines->setLineWidthPx(3.0);
        lines->setDashPattern(Qt::DashLine);
    }));
    for (const NetworkSegment &segment : c2Segments()) {
        QCOMPARE(segment.width, 6.0f);
        QCOMPARE(segment.dash, 36.0f);
        QCOMPARE(segment.pattern, 2.0f);
    }
    // Its own arrowheads beside the model's: one per conduit, in its color and size.
    QVERIFY(rebuildAfter([&] {
        lines->setShowFlowArrows(true);
        lines->setArrowLengthPx(20.0);
        lines->setArrowWidthPx(10.0);
        lines->setArrowColor(QColor(10, 200, 30));
    }));
    int rowArrows = 0;
    for (const NetworkArrow &arrow : arrows())
        if (qFuzzyCompare(arrow.length, 20.0f) && qFuzzyCompare(arrow.width, 10.0f) &&
            arrow.color == pack(QColor(10, 200, 30)))
            ++rowArrows;
    QCOMPARE(rowArrows, model->categoryCount(SWMMModelLayer::CatConduits));
    QCOMPARE(arrows().size(), modelArrows + std::size_t(rowArrows));

    // Not drawn as a line: the model's line keeps its width, and a 6 px dot at C2's middle vertex,
    // with its own feature entry after the link's, takes the step's color in the line's place.
    QVERIFY(rebuildAfter([&] { lines->setRenderAsLine(false); }));
    for (const NetworkSegment &segment : c2Segments()) {
        QCOMPARE(segment.width, modelWidth);
        QCOMPARE(segment.dash, 0.0f);
    }
    const std::vector<quint32> c2Features = featuresOf(NetworkFeature::Link, c2);
    QCOMPARE(c2Features.size(), std::size_t(2));
    QVERIFY(segmentsOf(c2Features.back()).empty());
    const std::vector<NetworkMarker> dots = markersOf(c2Features.back());
    QCOMPARE(dots.size(), std::size_t(1));
    QCOMPARE(dots.front().size, 6.0f);
    QCOMPARE(int(dots.front().shape), int(MarkerShape::Circle));
    QTRY_VERIFY(h.globe->resultColors() &&
                h.globe->resultColors()->networkRevision == h.globe->network()->revision);
    // The dot takes the color 2D paints C2 with (the kind's per-feature colors); the line none.
    SWMMModelLayer::Category c2Category = SWMMModelLayer::CatConduits;
    int c2Row = -1;
    QVERIFY(model->findObjectLocation(QStringLiteral("C2"), &c2Category, &c2Row));
    const QColor c2Shown = results->displayedColors(c2Category).value(c2Row);
    QVERIFY2(c2Shown.isValid(), "2D paints no color for C2");
    QCOMPARE(h.globe->resultColors()->colors.at(c2Features.back()), pack(c2Shown));
    QCOMPARE(h.globe->resultColors()->colors.at(c2Features.front()), 0u);
}

void TestGlobeNetworkView::resultsShowWithTheModelHidden()
{
    // R34 (owner 2026-12-08: "the 1d output cannot be turned on independently from the model
    // instance"): in 2D the results layer paints the network with the model layer hidden. In 3D
    // the network then stays, every model color transparent, so only the results' colors show,
    // and the model's selection is highlighted (owner 2026-12-10, R2: the results layer selects
    // for the hidden model, as in 2D).
    const QString folder = outputDir() + QStringLiteral("/results-only");
    QVERIFY(QDir().mkpath(folder));
    const QString inp = folder + QStringLiteral("/scene_network.inp");
    QFile::remove(inp);
    QVERIFY(QFile::copy(fixture(QStringLiteral("scene_network.inp")), inp));
    const QString out = folder + QStringLiteral("/scene_network.out");
    QCOMPARE(swmm_engine_run(inp.toUtf8().constData(),
                             (folder + QStringLiteral("/scene_network.rpt")).toUtf8().constData(),
                             out.toUtf8().constData(), nullptr),
             0);

    Harness h;
    QVERIFY(h.open());
    SWMMModelLayer *model = h.window->modelLayer();
    auto *results = new SWMMResultsLayer(out, model, h.ws);
    QList<QString> warnings, errors;
    QVERIFY2(results->openResults(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    h.canvas->addLayer(results, true);
    results->setCurrentTimeStep(2);
    model->setSelectedElementNames({QStringLiteral("J2")});
    QVERIFY(QTest::qWaitFor([&] { return h.globe->network() && h.globe->resultColors(); }, 5000));

    struct Kind {
        SWMMModelLayer::Category category;
        NetworkFeature::Kind kind;
    };
    const Kind kinds[] = {{SWMMModelLayer::CatJunctions, NetworkFeature::Node},
                          {SWMMModelLayer::CatOutfalls, NetworkFeature::Node},
                          {SWMMModelLayer::CatConduits, NetworkFeature::Link}};
    // Whether the 3D network shows the results alone; \p why says where it does not.
    const auto resultsAlone = [&](QString &why) {
        const std::shared_ptr<const NetworkSnapshot> network = h.globe->network();
        const std::shared_ptr<const ResultColorsSnapshot> colors = h.globe->resultColors();
        if (!network || network->features.empty()) {
            why = QStringLiteral("the 3D view draws no network with the model layer hidden");
            return false;
        }
        if (!colors || colors->networkRevision != network->revision ||
            colors->colors.size() != network->features.size()) {
            why = QStringLiteral("no result colors for the shown network");
            return false;
        }
        // C2: the results' Conduits row draws its own flow arrows, in its arrow color, as in 2D.
        const quint32 rowArrow =
            pack(results->featureSublayer(SWMMModelLayer::CatConduits)->lineStyle()->arrowColor());
        for (const NetworkChunk &chunk : network->chunks) {
            const bool opaque =
                std::any_of(chunk.segments.cbegin(), chunk.segments.cend(),
                            [](const NetworkSegment &s) { return (s.color >> 24) != 0; }) ||
                std::any_of(chunk.markers.cbegin(), chunk.markers.cend(),
                            [](const NetworkMarker &m) {
                                return (m.fill >> 24) != 0 || (m.outline >> 24) != 0;
                            }) ||
                std::any_of(chunk.arrows.cbegin(), chunk.arrows.cend(),
                            [rowArrow](const NetworkArrow &a) {
                                return (a.color >> 24) != 0 && a.color != rowArrow;
                            });
            if (opaque) {
                why = QStringLiteral("a model color shows with the model layer hidden");
                return false;
            }
        }
        for (const Kind &kind : kinds) {
            const QVector<QColor> shown = results->displayedColors(kind.category);
            for (int row = 0; row < model->categoryCount(kind.category); ++row) {
                const int soa = model->soaIndexAt(kind.category, row);
                int feature = -1;
                for (std::size_t f = 0; f < network->features.size(); ++f)
                    if (network->features[f].kind == kind.kind && network->features[f].index == soa)
                        feature = int(f);
                const QColor resolved = shown.value(row);
                const quint32 expected = resolved.isValid() ? pack(resolved) : 0u;
                if (feature < 0 || colors->colors[std::size_t(feature)] != expected) {
                    why = QStringLiteral("%1: the 3D network has %2, the results paint %3")
                              .arg(model->objectNameAt(kind.category, row),
                                   feature < 0
                                       ? QStringLiteral("no feature")
                                       : QString::number(colors->colors[std::size_t(feature)], 16),
                                   describe(resolved));
                    return false;
                }
            }
        }
        const std::shared_ptr<const SelectionSnapshot> selection =
            h.globe->sceneItem()->selection();
        if (!selection || selection->networkRevision != network->revision ||
            std::none_of(selection->flags.cbegin(), selection->flags.cend(),
                         [](quint8 flag) { return flag != 0; })) {
            why = QStringLiteral("the model's selection is not highlighted with the model hidden");
            return false;
        }
        return true;
    };

    model->setVisible(false);
    QString why;
    QVERIFY2(QTest::qWaitFor([&] { return resultsAlone(why); }, 5000), qPrintable(why));

    // The results hidden too: nothing of the network.
    results->setVisible(false);
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     const auto network = h.globe->network();
                     return !network || network->features.empty();
                 },
                 5000),
             "the network stays with the model and its results hidden");

    // The model shown again: its own colors are back.
    model->setVisible(true);
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     const auto network = h.globe->network();
                     if (!network)
                         return false;
                     for (const NetworkChunk &chunk : network->chunks)
                         for (const NetworkMarker &marker : chunk.markers)
                             if ((marker.fill >> 24) != 0)
                                 return true;
                     return false;
                 },
                 5000),
             "the model's colors do not come back with the model layer");
}

void TestGlobeNetworkView::resultsOnlySelectionShowsIn3D()
{
    // Owner 2026-12-10 (R2, "1D results should be independently selectable"): with the model layer
    // hidden and its results shown, a click on what the 3D view draws selects it for the model (the
    // selection stays shared), the run becomes the active one, the 3D view highlights it, and a
    // click on the ground clears it. Under a pipe's pixel the 3D view's map point is the drawn pipe
    // point (R10), so the tool's map search would reach C2 too; the click lands near J2, which the
    // search's node tier would take instead, so only the view's own pick names C2.
    const QString folder = outputDir() + QStringLiteral("/results-only-selection");
    QVERIFY(QDir().mkpath(folder));
    const QString inp = folder + QStringLiteral("/scene_network.inp");
    QFile::remove(inp);
    QVERIFY(QFile::copy(fixture(QStringLiteral("scene_network.inp")), inp));
    const QString out = folder + QStringLiteral("/scene_network.out");
    QCOMPARE(swmm_engine_run(inp.toUtf8().constData(),
                             (folder + QStringLiteral("/scene_network.rpt")).toUtf8().constData(),
                             out.toUtf8().constData(), nullptr),
             0);

    Harness h;
    QVERIFY(h.open());
    SWMMModelLayer *model = h.window->modelLayer();
    auto *results = new SWMMResultsLayer(out, model, h.ws);
    QList<QString> warnings, errors;
    QVERIFY2(results->openResults(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    h.canvas->addLayer(results, true);
    results->setCurrentTimeStep(2);
    const QString dem =
        writeGround(QStringLiteral("ground_3857.tif"), [](double, double) { return kGround; });
    QVERIFY(!dem.isEmpty());
    QVERIFY2(h.loadTerrain(dem, 0.0, 60.0), "the DEM never reached the 3D view");
    model->clearSelection();
    model->setVisible(false);
    QTRY_VERIFY2(h.globe->network() && h.globe->network()->elevated && h.globe->resultColors() &&
                     h.globe->resultColors()->networkRevision == h.globe->network()->revision,
                 "the results alone never reached the 3D view");
    h.window->activateSelectTool();
    auto *select = h.tool<OpenSWMMVisMapToolSelect>();
    QVERIFY(select);
    QCOMPARE(h.globe->activeTool(), static_cast<OpenSWMMVisMapTool *>(select));
    // The main window (SWMMVis::onActiveSubWindowChanged) makes the picked run the active one; the
    // harness has no main window, so the test wires the same connection.
    connect(select, &OpenSWMMVisMapToolSelect::resultsLayerPicked, h.window,
            &SWMMVisProjectWindow::setActiveResultsLayer);
    h.window->setActiveResultsLayer(nullptr);
    // The tool's map search (the 2D rule, R1) would reach C2 as well: under a pipe's pixel the 3D
    // view's map point is the drawn pipe point itself (GlobeView::toMapCoords, R10). The search's
    // node tier tells the two apart: with a wide click tolerance, a pixel on C2 20 m from J2 (well
    // outside J2's glyph) names C2 through the view's pick and J2 through the search. The premise
    // is checked below.
    auto *prefs = PreferencesManager::instance();
    struct RestoreTolerance {
        int px;
        ~RestoreTolerance() { PreferencesManager::instance()->setClickTolerancePx(px); }
    } restoreTolerance{prefs->clickTolerancePx()};
    constexpr int kWidePx = 40;
    prefs->setClickTolerancePx(kWidePx);
    QCOMPARE(select->pixelTolerance(), kWidePx);

    // C2's axis falls 1 m from J2 to O1 (inverts 9 and 8): 9.5 m at J2, kC2Axis at its middle.
    const GeoFrame &frame = *h.globe->frame();
    constexpr double kJ2X = 1161300.0;
    const double nearJ2X = kJ2X + 20.0;
    const double axis = kC2Axis + 0.5 * (kC2X - nearJ2X) / (kC2X - kJ2X);
    Vec3d pipe;
    QVERIFY(frame.canvasToWorld(nearJ2X, kC2Y, axis, pipe));
    const std::optional<QPointF> at = h.globe->camera()->view().pixelAt(pipe);
    QVERIFY(at && h.globe->rect().contains(at->toPoint()));
    const QPoint onPipe(int(std::lround(at->x())), int(std::lround(at->y())));
    double mapX = 0.0, mapY = 0.0, farX = 0.0, farY = 0.0;
    select->toMapCoords(onPipe.x(), onPipe.y(), mapX, mapY);
    select->toMapCoords(onPipe.x() + kWidePx, onPipe.y() + kWidePx, farX, farY);
    const double searchTolerance = std::max(std::abs(farX - mapX), std::abs(farY - mapY));
    const double toJ2 = std::hypot(mapX - kJ2X, mapY - kC2Y);
    QVERIFY2(toJ2 < searchTolerance,
             qPrintable(QStringLiteral("J2 is %1 m from the map point under C2's pixel, beyond "
                                       "the map search's %2 m")
                            .arg(toJ2)
                            .arg(searchTolerance)));
    click(select, onPipe);
    QTRY_VERIFY2(model->selectedElementNames() == QStringList{QStringLiteral("C2")},
                 qPrintable(QStringLiteral("the click on C2 selected {%1}")
                                .arg(model->selectedElementNames().join(QLatin1String(", ")))));
    QCOMPARE(h.window->activeResultsLayer(), results);

    // The 3D view highlights it, and nothing else.
    SWMMModelLayer::Category category = SWMMModelLayer::NumCategories;
    int row = -1;
    QVERIFY(model->findObjectLocation(QStringLiteral("C2"), &category, &row));
    const int soa = model->soaIndexAt(category, row);
    const auto highlighted = [&](QString &why) {
        const std::shared_ptr<const NetworkSnapshot> network = h.globe->network();
        const std::shared_ptr<const SelectionSnapshot> selection =
            h.globe->sceneItem()->selection();
        if (!network || !selection || selection->networkRevision != network->revision ||
            selection->flags.size() != network->features.size()) {
            why = QStringLiteral("no selection for the shown network");
            return false;
        }
        for (std::size_t f = 0; f < network->features.size(); ++f) {
            const NetworkFeature &feature = network->features[f];
            const bool c2 = feature.kind == NetworkFeature::Link && feature.index == soa;
            if ((selection->flags[f] != 0) != c2) {
                why = QStringLiteral("feature %1 (kind %2, index %3) is %4")
                          .arg(f)
                          .arg(int(feature.kind))
                          .arg(feature.index)
                          .arg(selection->flags[f] ? QStringLiteral("highlighted")
                                                   : QStringLiteral("not highlighted"));
                return false;
            }
        }
        return true;
    };
    QString why;
    QVERIFY2(QTest::qWaitFor([&] { return highlighted(why); }, 5000), qPrintable(why));

    // A click on the ground, away from the network, clears it.
    Vec3d ground;
    QVERIFY(frame.canvasToWorld(kC2X, kC2Y - 50.0, kGround, ground));
    const std::optional<QPointF> off = h.globe->camera()->view().pixelAt(ground);
    QVERIFY(off && h.globe->rect().contains(off->toPoint()));
    click(select, QPoint(int(std::lround(off->x())), int(std::lround(off->y()))));
    QTRY_VERIFY(model->selectedElementNames().isEmpty());
    QTRY_VERIFY2(h.globe->sceneItem()->selection() &&
                     std::none_of(h.globe->sceneItem()->selection()->flags.cbegin(),
                                  h.globe->sceneItem()->selection()->flags.cend(),
                                  [](quint8 flag) { return flag != 0; }),
                 "the highlight stays after the selection is cleared");
}

void TestGlobeNetworkView::resultRowLabelsReachThe3DView()
{
    // C5: a results row's labels (its LabelConfig, or the results layer's) paint in the 3D view's
    // overlay as the 2D scene paints them: the row's config, the text of the current step, and
    // with the model layer hidden too.
    const QString folder = outputDir() + QStringLiteral("/row-labels");
    QVERIFY(QDir().mkpath(folder));
    const QString inp = folder + QStringLiteral("/scene_network.inp");
    QFile::remove(inp);
    QVERIFY(QFile::copy(fixture(QStringLiteral("scene_network.inp")), inp));
    const QString out = folder + QStringLiteral("/scene_network.out");
    QCOMPARE(swmm_engine_run(inp.toUtf8().constData(),
                             (folder + QStringLiteral("/scene_network.rpt")).toUtf8().constData(),
                             out.toUtf8().constData(), nullptr),
             0);

    Harness h;
    QVERIFY(h.open());
    SWMMModelLayer *model = h.window->modelLayer();
    model->setShowLabels(false);
    auto *results = new SWMMResultsLayer(out, model, h.ws);
    QList<QString> warnings, errors;
    QVERIFY2(results->openResults(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    QVERIFY(results->totalTimeSteps() >= 10);
    h.canvas->addLayer(results, true);
    results->setCurrentTimeStep(2);
    QVERIFY(QTest::qWaitFor([&] { return h.globe->network() && h.globe->resultColors(); }, 5000));
    SceneOverlayWidget *overlay = h.globe->sceneOverlay();
    QVERIFY(overlay);
    OpenSWMM::Render::FeatureSublayer *junctions =
        results->featureSublayer(SWMMModelLayer::CatJunctions);
    QVERIFY(junctions && junctions->featureStyle());
    double j2X = 0.0;
    double j2Y = 0.0;
    QVERIFY(model->elementPosition(QStringLiteral("J2"), &j2X, &j2Y));

    // The overlay's label pixels in J2's label box for \p text in \p cfg's font and placement.
    const auto inked = [&](const OpenSWMM::Render::LabelConfig &cfg, const QString &text) {
        const std::optional<QPointF> pixel = h.globe->visiblePixel(j2X, j2Y);
        if (!pixel)
            return -1;
        QImage image(overlay->size(), QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        overlay->render(&image, QPoint(), QRegion(), QWidget::DrawChildren);
        const QFontMetricsF metrics(cfg.effectiveFont());
        const QSizeF size(metrics.horizontalAdvance(text), metrics.height());
        const QRect box = OpenSWMM::Render::LabelPainter::labelRect(cfg, *pixel, size)
                              .toAlignedRect()
                              .intersected(image.rect());
        int count = 0;
        for (int y = box.top(); y <= box.bottom(); ++y)
            for (int x = box.left(); x <= box.right(); ++x)
                if (qAlpha(image.pixel(x, y)) > 64)
                    ++count;
        return count;
    };
    // The texts the 2D scene paints for the results layer.
    const auto paintedIn2D = [&]() {
        QGraphicsScene scene;
        results->populateScene(&scene, MapExtent(), nullptr);
        QStringList texts;
        const QList<QGraphicsItem *> items = scene.items();
        for (QGraphicsItem *item : items)
            if (auto *label = qgraphicsitem_cast<QGraphicsSimpleTextItem *>(item))
                if (label->data(0).value<quintptr>() == reinterpret_cast<quintptr>(results))
                    texts << label->text();
        results->depopulateScene(&scene);
        return texts;
    };
    const QString j2 = QStringLiteral("J2");
    QVERIFY2(!results->rowLabels(SWMMModelLayer::CatJunctions), "an unlabeled row labels");
    QCOMPARE(inked(model->labelConfig(), j2), 0);

    // The Junctions row labels "{name}: {depth} deep" in a large red font: the overlay paints J2's
    // text of this step, the one 2D paints.
    OpenSWMM::Render::LabelConfig rowConfig;
    rowConfig.enabled = true;
    rowConfig.expression = QStringLiteral("{name}: {depth} deep");
    rowConfig.fontSizePt = 16.0;
    rowConfig.color = QColor(200, 30, 30);
    junctions->featureStyle()->setLabelConfig(rowConfig);
    const std::optional<SWMMResultsLayer::RowLabels> row =
        results->rowLabels(SWMMModelLayer::CatJunctions);
    QVERIFY2(row.has_value(), "the Junctions row does not label with its config on");
    QCOMPARE(row->config.fontSizePt, 16.0);
    const QString text = results->rowLabelText(*row, j2);
    QVERIFY2(text.startsWith(QLatin1String("J2: ")) && text.endsWith(QLatin1String(" deep")) &&
                 text.size() > QStringLiteral("J2:  deep").size(),
             qPrintable(text));
    const QStringList in2D = paintedIn2D();
    QVERIFY2(in2D.contains(text), qPrintable(QStringLiteral("2D paints [%1], 3D would paint %2")
                                                 .arg(in2D.join(QLatin1String(" | ")), text)));
    QVERIFY2(QTest::qWaitFor([&] { return inked(rowConfig, text) > 3; }, 5000),
             "the Junctions row's label of J2 is not painted");

    // A later step with another depth changes the text and the overlay follows.
    const quint64 before = hashOfLabels(overlay);
    QString later;
    for (int step = 3; step < results->totalTimeSteps() && later.isEmpty(); ++step) {
        results->setCurrentTimeStep(step);
        const QString at =
            results->rowLabelText(*results->rowLabels(SWMMModelLayer::CatJunctions), j2);
        if (at != text)
            later = at;
    }
    QVERIFY2(!later.isEmpty(), "no later step changes J2's depth");
    QVERIFY2(QTest::qWaitFor([&] { return hashOfLabels(overlay) != before; }, 5000),
             "the overlay keeps the earlier step's text");
    QVERIFY(QTest::qWaitFor([&] { return inked(rowConfig, later) > 3; }, 5000));

    // With the model layer hidden the row's labels stay, as in 2D.
    model->setVisible(false);
    QVERIFY2(QTest::qWaitFor([&] { return inked(rowConfig, later) > 3; }, 5000),
             "the row's labels go with the hidden model");
    model->setVisible(true);

    // The row's config off: nothing (the model's labels are off); the results layer's own config
    // on: "name: value unit" for every shown row, in its font.
    rowConfig.enabled = false;
    junctions->featureStyle()->setLabelConfig(rowConfig);
    QVERIFY(QTest::qWaitFor([&] { return inked(rowConfig, later) == 0; }, 5000));
    OpenSWMM::Render::LabelConfig layerConfig = results->labelConfig();
    layerConfig.enabled = true;
    layerConfig.fontSizePt = 14.0;
    results->setLabelConfig(layerConfig);
    const std::optional<SWMMResultsLayer::RowLabels> layerRow =
        results->rowLabels(SWMMModelLayer::CatJunctions);
    QVERIFY2(layerRow.has_value(), "the layer's config does not label the Junctions row");
    QCOMPARE(layerRow->config.fontSizePt, 14.0);
    const QString byLayer = results->rowLabelText(*layerRow, j2);
    QVERIFY2(byLayer.startsWith(QLatin1String("J2: ")) && byLayer != later, qPrintable(byLayer));
    QVERIFY2(paintedIn2D().contains(byLayer), qPrintable(byLayer));
    QVERIFY2(QTest::qWaitFor([&] { return inked(layerConfig, byLayer) > 3; }, 5000),
             "the results layer's labels are not painted");

    // The results layer hidden: no label at J2.
    results->setVisible(false);
    QVERIFY(QTest::qWaitFor([&] { return inked(layerConfig, byLayer) == 0; }, 5000));
}

void TestGlobeNetworkView::resultRowColorsReachTheDrape()
{
    // C4 (W, owner 2026-12-10): the results' Subcatchments row colors the subcatchments' ground
    // decal as 2D paints the polygons (displayedColors, at the results layer's opacity), step by
    // step; the kind's fill where the row paints none, and again once the results layer hides.
    const QString folder = outputDir() + QStringLiteral("/drape-colors");
    QVERIFY(QDir().mkpath(folder));
    const QString inp = folder + QStringLiteral("/scene_network.inp");
    QFile::remove(inp);
    QVERIFY(QFile::copy(fixture(QStringLiteral("scene_network.inp")), inp));
    {
        // The engine writes subcatchment results only when [REPORT] asks for them.
        QFile file(inp);
        QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Text));
        QString text = QString::fromUtf8(file.readAll());
        file.close();
        text.replace(QLatin1String("[REPORT]\n"), QLatin1String("[REPORT]\nSUBCATCHMENTS ALL\n"));
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
        file.write(text.toUtf8());
    }
    const QString out = folder + QStringLiteral("/scene_network.out");
    QCOMPARE(swmm_engine_run(inp.toUtf8().constData(),
                             (folder + QStringLiteral("/scene_network.rpt")).toUtf8().constData(),
                             out.toUtf8().constData(), nullptr),
             0);

    Harness h;
    QVERIFY(h.open());
    SWMMModelLayer *model = h.window->modelLayer();
    auto *results = new SWMMResultsLayer(out, model, h.ws);
    QList<QString> warnings, errors;
    QVERIFY2(results->openResults(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    QVERIFY(results->totalTimeSteps() >= 10);
    h.canvas->addLayer(results, true);
    results->setCurrentTimeStep(2);
    QVERIFY(QTest::qWaitFor([&] { return h.globe->network() && h.globe->resultColors(); }, 5000));
    const GeoFrame &frame = *h.globe->frame();
    OpenSWMM::Render::FeatureSublayer *polygons =
        results->featureSublayer(SWMMModelLayer::CatSubcatchments);
    QVERIFY(polygons);
    polygons->setVisible(true);
    SWMMModelLayer::Category s1Category = SWMMModelLayer::CatSubcatchments;
    int s1Row = -1;
    QVERIFY(model->findObjectLocation(QStringLiteral("S1"), &s1Category, &s1Row));

    // The decal's color of S1 (the fixture's one subcatchment): what 2D paints it with.
    const auto colorOf = [](const std::shared_ptr<const MeshColorsSnapshot> &colors) -> QColor {
        if (!colors || colors->colors.empty())
            return QColor();
        const quint32 c = colors->colors.front();
        return QColor(int(c & 0xff), int((c >> 8) & 0xff), int((c >> 16) & 0xff), int(c >> 24));
    };
    const auto near = [](const QColor &a, const QColor &b) {
        return a.isValid() && b.isValid() && std::abs(a.red() - b.red()) <= 3 &&
               std::abs(a.green() - b.green()) <= 3 && std::abs(a.blue() - b.blue()) <= 3;
    };
    QTRY_VERIFY(h.globe->catchments() && h.globe->catchments()->rows.size() == 1);
    const std::shared_ptr<const CatchmentDecal> decal = h.globe->catchments();
    const QColor shown = results->displayedColors(s1Category).value(s1Row);
    QVERIFY2(shown.isValid(), "2D paints no color for S1");
    const QColor built = colorOf(buildCatchmentColors(*model, results, *decal));
    QVERIFY2(
        near(built, shown),
        qPrintable(
            QStringLiteral("the decal paints %1, 2D %2").arg(describe(built), describe(shown))));
    QCOMPARE(built.alpha(), int(std::lround(shown.alpha() * results->opacity())));
    const QColor modelFill = model->subcatchmentSymbol().fillColor;
    QVERIFY2(near(colorOf(buildCatchmentColors(*model, nullptr, *decal)), modelFill),
             "without the results the decal leaves the kind's fill");
    QVERIFY(!near(modelFill, shown));

    // The globe's own decal follows the steps: the view's colors are the step's.
    QTRY_VERIFY2(
        near(colorOf(h.globe->catchmentColors()), shown),
        qPrintable(QStringLiteral("the view's decal paints %1, 2D %2")
                       .arg(describe(colorOf(h.globe->catchmentColors())), describe(shown))));
    QColor later;
    for (int step = 3; step < results->totalTimeSteps() && !later.isValid(); ++step) {
        results->setCurrentTimeStep(step);
        const QColor at = results->displayedColors(s1Category).value(s1Row);
        if (at.isValid() && at.rgb() != shown.rgb())
            later = at;
    }
    QVERIFY2(later.isValid(), "no later step recolors S1");
    // The step's classification may settle after the call (the layer's pool): the decal must
    // paint what 2D paints once both are still.
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     later = results->displayedColors(s1Category).value(s1Row);
                     return later.isValid() && later.rgb() != shown.rgb() &&
                            near(colorOf(h.globe->catchmentColors()), later);
                 },
                 5000),
             qPrintable(describe(colorOf(h.globe->catchmentColors()))));

    // Hidden, the results layer leaves the kind's fill.
    results->setVisible(false);
    QTRY_VERIFY2(near(colorOf(h.globe->catchmentColors()), modelFill),
                 qPrintable(describe(colorOf(h.globe->catchmentColors()))));
}

void TestGlobeNetworkView::zoomInThenSelectInThe3DView()
{
    // Owner report 2026-12-07 (Bellinge, 3D): after Zoom In, Select would not come back: its
    // button stayed off, a click still zoomed and nothing was selected. Real clicks on the widget
    // under the pointer, as Qt delivers them.
    Harness h;
    QVERIFY(h.open());
    SWMMModelLayer *model = h.window->modelLayer();
    auto *select = h.tool<OpenSWMMVisMapToolSelect>();
    QVERIFY(select);
    const GeoFrame &frame = *h.globe->frame();
    SceneCameraModel *camera = h.globe->camera();
    SceneNavigationController *navigation = h.globe->navigation();
    const auto clickAt = [&](const QPoint &at) {
        QWidget *under = h.canvas->childAt(at);
        QWidget *target = under ? under : h.canvas;
        QTest::mouseClick(target, Qt::LeftButton, Qt::NoModifier, target->mapFrom(h.canvas, at));
        return target;
    };
    const auto pixelOfJ2 = [&]() -> std::optional<QPoint> {
        Vec3d world;
        if (!frame.canvasToWorld(kJ2X, kC2Y, 0.0, world))
            return std::nullopt;
        const std::optional<QPointF> pixel = camera->view().pixelAt(world);
        if (!pixel)
            return std::nullopt;
        return h.globe->mapTo(h.canvas,
                              QPoint(int(std::lround(pixel->x())), int(std::lround(pixel->y()))));
    };
    Vec3d target;
    QVERIFY(frame.canvasToWorld(kC2X, kC2Y, 0.0, target));
    camera->setMode(SceneCameraModel::Mode::Plan);
    camera->lookAt(target, 600.0, 0.0, 0.0);
    model->clearSelection();

    h.window->activateZoomInTool();
    QVERIFY(h.canvas->activeTool() != select);
    std::optional<QPoint> j2 = pixelOfJ2();
    QVERIFY(j2);
    const double before = camera->range();
    QWidget *receiver = clickAt(*j2);
    QVERIFY2(receiver == h.globe, receiver->metaObject()->className());
    QTRY_VERIFY(camera->range() < 0.9 * before && !navigation->isAnimating());
    QVERIFY(model->selectedElementNames().isEmpty());

    h.window->activateSelectTool();
    QCOMPARE(h.canvas->activeTool(), static_cast<OpenSWMMVisMapTool *>(select));
    j2 = pixelOfJ2();
    QVERIFY(j2);
    const double zoomed = camera->range();
    clickAt(*j2);
    QTRY_COMPARE(model->selectedElementNames(), QStringList{QStringLiteral("J2")});
    QTest::qWait(100);
    QCOMPARE(camera->range(), zoomed);
}

void TestGlobeNetworkView::placementRebuildsTheNetwork()
{
    Harness h;
    QVERIFY(h.open());
    const QString dem =
        writeGround(QStringLiteral("ground_3857.tif"), [](double, double) { return kGround; });
    QVERIFY(!dem.isEmpty());
    QVERIFY2(h.loadTerrain(dem, 0.0, 45.0), "the DEM never reached the 3D view");
    TerrainDisplayModel *display = h.window->terrainDisplay();
    QTRY_VERIFY(h.globe->network() && h.globe->network()->elevated && !h.globe->network()->onTop);
    display->setNetworkPlacement(NetworkPlacement::OnSurface);
    QTRY_VERIFY(h.globe->network() && !h.globe->network()->elevated && h.globe->network()->onTop);
    display->setNetworkPlacement(NetworkPlacement::AtInvertsSeeThrough);
    QTRY_VERIFY(h.globe->network() && h.globe->network()->elevated && h.globe->network()->onTop);
}

namespace
{

/*! \brief Datum: whether the view's network has a glyph within a centimeter of \p world. */
bool glyphAt(const GlobeView &globe, const Vec3d &world)
{
    const std::shared_ptr<const NetworkSnapshot> network = globe.network();
    if (!network)
        return false;
    for (const NetworkChunk &chunk : network->chunks)
        for (const NetworkMarker &marker : chunk.markers) {
            const Vec3d at =
                chunk.anchor + Vec3d(marker.position[0], marker.position[1], marker.position[2]);
            if ((at - world).length() <= 0.01)
                return true;
        }
    return false;
}

/*! \brief Datum: a 40 m quad mesh layer centered on (\p x, \p y) in the model's CRS, its four
 *         corners at bed \p bed m, added to \p h's canvas. */
SWMM2DMeshLayer *addQuadMesh(Harness &h, double x, double y, double bed)
{
    mesh::MeshResult result;
    for (const QPointF &corner : {QPointF(x - 20.0, y - 20.0), QPointF(x + 20.0, y - 20.0),
                                  QPointF(x + 20.0, y + 20.0), QPointF(x - 20.0, y + 20.0)}) {
        mesh::MeshVertex vertex;
        vertex.xy = corner;
        vertex.z = bed;
        result.vertices.append(vertex);
    }
    mesh::MeshTriangle quad;
    quad.v0 = 0;
    quad.v1 = 1;
    quad.v2 = 2;
    quad.v3 = 3;
    result.triangles.append(quad);
    auto *meshLayer = new SWMM2DMeshLayer(std::move(result), QString(), nullptr);
    meshLayer->setMeshUnitsSI(true);
    if (h.window->modelLayer()->srs())
        meshLayer->setSRS(new SpatialReferenceSystem(*h.window->modelLayer()->srs(), meshLayer),
                          true);
    h.canvas->addLayer(meshLayer, false);
    return meshLayer;
}

/*! \brief Datum: the height over the ellipsoid where the ray through the view's center lands. */
std::optional<double> centerHeight(const GlobeView &globe)
{
    SceneCameraModel *camera = globe.camera();
    const QPointF center(0.5 * camera->view().viewport.width(),
                         0.5 * camera->view().viewport.height());
    const std::optional<Vec3d> hit = camera->worldAt(center);
    double x = 0.0;
    double y = 0.0;
    double height = 0.0;
    if (!hit || !globe.frame()->worldToCanvas(*hit, x, y, height))
        return std::nullopt;
    return height;
}

} // namespace

void TestGlobeNetworkView::theNetworkStandsOnTheDatumWithoutATerrain()
{
    // Datum (owner 2026-12-09): opened without a DEM, the view's surface is the reference plane at
    // the network's lowest invert (O1's, 8 m): the network stands at its inverts, drawn on top,
    // whatever the placement; the ray through the view's center meets the plane; J2's glyph is on
    // its rim (12 m) and O1's on its invert; the exaggeration pivots on the datum.
    Harness h;
    QVERIFY(h.open());
    TerrainDisplayModel *display = h.window->terrainDisplay();
    QVERIFY(display);
    QTRY_VERIFY(h.globe->network() && h.globe->network()->elevated && h.globe->network()->onTop);
    QTRY_COMPARE(display->baseHeight(), 8.0);
    QCOMPARE(display->surfaceKind(), HeightField::SurfaceKind::Reference);
    QCOMPARE(h.globe->heightField().kind(), HeightField::SurfaceKind::Reference);
    QCOMPARE(h.globe->heightField().baseHeight(), 8.0);
    const GeoFrame &frame = *h.globe->frame();
    SceneCameraModel *camera = h.globe->camera();
    Vec3d target;
    QVERIFY(frame.canvasToWorld(kC2X, kC2Y, 8.0, target));
    camera->setMode(SceneCameraModel::Mode::Perspective);
    camera->lookAt(target, 400.0, 0.0, 45.0);
    const std::optional<double> ground = centerHeight(*h.globe);
    QVERIFY(ground);
    QVERIFY2(std::abs(*ground - 8.0) < 0.01, qPrintable(QStringLiteral("%1 m").arg(*ground)));

    Vec3d j2Rim;
    Vec3d o1;
    QVERIFY(frame.canvasToWorld(kJ2X, kC2Y, 12.0, j2Rim));
    QVERIFY(frame.canvasToWorld(kO1X, kC2Y, 8.0, o1));
    QTRY_VERIFY2(glyphAt(*h.globe, j2Rim), "J2's glyph is not on its rim");
    QVERIFY2(glyphAt(*h.globe, o1), "O1's glyph is not on its invert");

    // Exaggeration 3 about the datum: J2's rim (12 m) at 8 + 4 * 3 = 20 m; the datum stays.
    display->setExaggeration(3.0);
    Vec3d j2Tall;
    QVERIFY(frame.canvasToWorld(kJ2X, kC2Y, 20.0, j2Tall));
    QTRY_VERIFY2(glyphAt(*h.globe, j2Tall), "J2's glyph did not rise with the exaggeration");
    QCOMPARE(display->baseHeight(), 8.0);
    display->setExaggeration(1.0);
    QTRY_VERIFY(glyphAt(*h.globe, j2Rim));

    // At inverts is the plane's own placement (owner 2026-12-10: explicit): at the inverts, on
    // top.
    QVERIFY(display->networkPlacement() == NetworkPlacement::AtInverts);
    QVERIFY(h.globe->network()->elevated && h.globe->network()->onTop);
    QVERIFY(glyphAt(*h.globe, j2Rim));

    // On surface: flat on the plane as 2D draws it (the plane's default, At inverts, stood it up).
    const quint64 upright = h.globe->network()->revision;
    display->setNetworkPlacement(NetworkPlacement::OnSurface);
    QTRY_VERIFY(h.globe->network() && h.globe->network()->revision != upright);
    QVERIFY(!h.globe->network()->elevated && h.globe->network()->onTop);
    Vec3d j2Flat;
    QVERIFY(frame.canvasToWorld(kJ2X, kC2Y, 8.0, j2Flat));
    QVERIFY2(glyphAt(*h.globe, j2Flat), "On surface: J2's glyph is not on the plane");
}

void TestGlobeNetworkView::aLineModelTakesItsDatumFromTheTerrain()
{
    // Datum: a model whose nodes all lie on one line has an extent without area. The terrain's
    // probe still samples the DEM along it, so the datum is the DEM's minimum there (R6), never a
    // zero that would drop the plane, the apron and the undraped mesh to sea level.
    Harness h;
    QVERIFY(h.open(fixture(QStringLiteral("scene_network_line.inp"))));
    TerrainDisplayModel *display = h.window->terrainDisplay();
    QVERIFY(display);
    QTRY_COMPARE(display->baseHeight(), 8.0); // O1's invert: the plane before any terrain
    const QString dem =
        writeGround(QStringLiteral("ground_line_3857.tif"), [](double, double) { return kGround; });
    QVERIFY(!dem.isEmpty());
    auto *ground = new GISRasterLayer(dem, h.ws);
    ground->setName(QStringLiteral("Ground"));
    h.canvas->addLayer(ground, false);
    h.window->setActiveTerrain(ground, false);
    QTRY_VERIFY_WITH_TIMEOUT(h.globe->terrain()->probe().ok, 10000);
    QTRY_COMPARE(display->baseHeight(), kGround);
    QCOMPARE(display->surfaceKind(), HeightField::SurfaceKind::Terrain);
}

void TestGlobeNetworkView::theTerrainTakesOverTheDatum()
{
    // Datum: a terrain makes its minimum the datum and the ground; dropped, the plane returns at
    // the lowest invert.
    Harness h;
    QVERIFY(h.open());
    TerrainDisplayModel *display = h.window->terrainDisplay();
    QTRY_COMPARE(display->baseHeight(), 8.0);
    const QString dem =
        writeGround(QStringLiteral("ground_3857.tif"), [](double, double) { return kGround; });
    QVERIFY(!dem.isEmpty());
    QVERIFY2(h.loadTerrain(dem, 0.0, 45.0), "the DEM never reached the 3D view");
    QTRY_COMPARE(display->surfaceKind(), HeightField::SurfaceKind::Terrain);
    QTRY_COMPARE(display->baseHeight(), kGround);
    QTRY_VERIFY(h.globe->network() && h.globe->network()->elevated && !h.globe->network()->onTop);
    const std::optional<double> ground = centerHeight(*h.globe);
    QVERIFY(ground && std::abs(*ground - kGround) < 0.5);

    display->setSource(TerrainSource{});
    QTRY_COMPARE(display->surfaceKind(), HeightField::SurfaceKind::Reference);
    QTRY_COMPARE(display->baseHeight(), 8.0);
    QTRY_VERIFY(h.globe->network() && h.globe->network()->elevated && h.globe->network()->onTop);
    const std::optional<double> plane = centerHeight(*h.globe);
    QVERIFY2(plane && std::abs(*plane - 8.0) < 0.01,
             qPrintable(QStringLiteral("%1 m").arg(plane.value_or(-1.0))));
}

void TestGlobeNetworkView::theSurfaceComboForcesTheKind()
{
    // Datum: the View tab's Ground combo. The flat plane leaves the terrain out (the plane at
    // the lowest invert, the network at its inverts on top); the terrain brings it back, with a
    // terrain's default placement (owner 2026-12-10): the network on the ground.
    Harness h;
    QVERIFY(h.open());
    TerrainDisplayModel *display = h.window->terrainDisplay();
    const QString dem =
        writeGround(QStringLiteral("ground_3857.tif"), [](double, double) { return kGround; });
    QVERIFY(!dem.isEmpty());
    QVERIFY2(h.loadTerrain(dem, 0.0, 45.0), "the DEM never reached the 3D view");
    QTRY_COMPARE(display->surfaceKind(), HeightField::SurfaceKind::Terrain);
    QTRY_COMPARE(display->baseHeight(), kGround);

    display->setHeightSource(HeightSource::ReferencePlane);
    QTRY_COMPARE(display->surfaceKind(), HeightField::SurfaceKind::Reference);
    QTRY_COMPARE(display->baseHeight(), 8.0);
    QTRY_VERIFY(h.globe->network() && h.globe->network()->elevated && h.globe->network()->onTop);
    QVERIFY(!h.globe->heightField().hasTerrain());

    QVERIFY(display->networkPlacement() == NetworkPlacement::AtInverts); // the plane's default

    display->setHeightSource(HeightSource::Terrain);
    QTRY_COMPARE_WITH_TIMEOUT(display->surfaceKind(), HeightField::SurfaceKind::Terrain, 15000);
    QTRY_COMPARE(display->baseHeight(), kGround);
    QVERIFY(display->networkPlacement() == NetworkPlacement::OnSurface);
    QTRY_VERIFY(h.globe->network() && !h.globe->network()->elevated);
    display->setNetworkPlacement(NetworkPlacement::AtInverts);
    QTRY_VERIFY(h.globe->network() && h.globe->network()->elevated && !h.globe->network()->onTop);
}

void TestGlobeNetworkView::theMeshBedIsTheSurfaceWithoutATerrain()
{
    // Datum: without a terrain a shown 2D mesh's bed is the ground. One 40 m quad about J2 with a
    // 15 m bed: the kind is Mesh, the datum the lowest of the bed and the inverts (8 m), the
    // surface over J2 the bed and over a point outside the mesh the plane; J2's glyph stands on the
    // bed. Hidden, the mesh is no ground and the plane returns.
    Harness h;
    QVERIFY(h.open());
    TerrainDisplayModel *display = h.window->terrainDisplay();
    QTRY_COMPARE(display->baseHeight(), 8.0);

    SWMM2DMeshLayer *meshLayer = addQuadMesh(h, kJ2X, kC2Y, 15.0);
    QTRY_COMPARE(display->surfaceKind(), HeightField::SurfaceKind::Mesh);
    QCOMPARE(display->baseHeight(), 8.0);
    // The document's first mesh is its Ground, the network on it (a mesh bed's default); this
    // case is about the network at its inverts under the bed.
    QVERIFY(display->heightSource() == HeightSource::MeshBed);
    QVERIFY(display->networkPlacement() == NetworkPlacement::OnSurface);
    display->setNetworkPlacement(NetworkPlacement::AtInverts);
    QTRY_VERIFY(h.globe->network() && h.globe->network()->elevated && !h.globe->network()->onTop);

    const GeoFrame &frame = *h.globe->frame();
    const HeightField &field = h.globe->heightField();
    double lon = 0.0;
    double lat = 0.0;
    QVERIFY(frame.canvasToGeodetic(kJ2X, kC2Y, lon, lat));
    QVERIFY2(std::abs(field.heightAt(lon, lat) - 15.0) < 1.0e-6,
             qPrintable(QStringLiteral("%1 m over J2").arg(field.heightAt(lon, lat))));
    QVERIFY(frame.canvasToGeodetic(kFreeX, kFreeY, lon, lat));
    QCOMPARE(field.heightAt(lon, lat), 8.0);
    QVERIFY(!field.groundAt(lon, lat));
    Vec3d j2OnBed;
    QVERIFY(frame.canvasToWorld(kJ2X, kC2Y, 15.0, j2OnBed));
    QTRY_VERIFY2(glyphAt(*h.globe, j2OnBed), "J2's glyph is not on the bed");

    meshLayer->setVisible(false);
    QTRY_COMPARE(display->surfaceKind(), HeightField::SurfaceKind::Reference);
    QTRY_COMPARE(display->baseHeight(), 8.0);
    Vec3d j2Rim;
    QVERIFY(frame.canvasToWorld(kJ2X, kC2Y, 12.0, j2Rim));
    QTRY_VERIFY2(glyphAt(*h.globe, j2Rim), "J2's glyph is not back on its rim");
}

void TestGlobeNetworkView::aMeshBelowTheInvertsSetsTheDatum()
{
    // Datum (owner 2026-12-09): the lowest of the mesh bed and the inverts. A quad with a 3 m bed,
    // under the lowest invert (O1, 8 m), takes the datum to 3 m. With the Surface set to the
    // reference plane the bed is no ground (the plane is the surface over the mesh too), but the
    // mesh still draws at its bed, so the plane stays at 3 m, under it.
    Harness h;
    QVERIFY(h.open());
    TerrainDisplayModel *display = h.window->terrainDisplay();
    QTRY_COMPARE(display->baseHeight(), 8.0);
    QVERIFY(addQuadMesh(h, kFreeX, kFreeY, 3.0));
    QTRY_COMPARE(display->surfaceKind(), HeightField::SurfaceKind::Mesh);
    QTRY_COMPARE(display->baseHeight(), 3.0);

    const GeoFrame &frame = *h.globe->frame();
    const HeightField &field = h.globe->heightField();
    double lon = 0.0;
    double lat = 0.0;
    QVERIFY(frame.canvasToGeodetic(kFreeX, kFreeY, lon, lat));
    QVERIFY2(field.groundAt(lon, lat), "the bed is not the ground over the mesh");

    display->setHeightSource(HeightSource::ReferencePlane);
    QTRY_COMPARE(display->surfaceKind(), HeightField::SurfaceKind::Reference);
    QTRY_COMPARE(display->baseHeight(), 3.0);
    QVERIFY2(!field.groundAt(lon, lat), "the bed is still the ground over the mesh");
    QCOMPARE(field.heightAt(lon, lat), 3.0);

    display->setHeightSource(HeightSource::MeshBed);
    QTRY_COMPARE(display->surfaceKind(), HeightField::SurfaceKind::Mesh);
    QTRY_VERIFY(field.groundAt(lon, lat));
}

void TestGlobeNetworkView::aMeshOnTheGroundIsDrawnAsGeometry()
{
    // Owner 2026-12-10 (the painted drape was blurred): wherever the mesh is placed, its cells
    // are drawn in 3D and nothing of it is painted into the imagery. On the ground (Draped, a
    // terrain's default) its vertices stand on the displayed terrain without a skirt, and the
    // terrain keeps no mask under the footprint (MeshPass paints the cells onto it per pixel,
    // owner 2026-12-10 M5); At bed elevations (the default without a terrain) draws it at its
    // bed with the skirt, the terrain cut out under cells that color every cell. The vertex
    // markers stay 3D throughout.
    Harness h;
    QVERIFY(h.open());
    TerrainDisplayModel *display = h.window->terrainDisplay();
    QVERIFY(addQuadMesh(h, kFreeX, kFreeY, 3.0));
    QTRY_VERIFY(h.globe->mesh() && h.globe->meshColors() && !h.globe->meshColors()->colors.empty());
    QVERIFY(display->heightSource() == HeightSource::MeshBed); // the document's first mesh
    QVERIFY(display->meshPlacement() == MeshPlacement::AtBed);
    QVERIFY2(!h.globe->heightField().meshOnGround(), "without a terrain the mesh is on the ground");
    QVERIFY2(!h.globe->mesh()->onGround, "without a terrain the snapshot is on the ground");
    const quint32 packed = h.globe->meshColors()->colors.front();
    QVERIFY2((packed >> 24) != 0u, "the mesh layer colors no cell");
    const QColor cell(int(packed & 0xffu), int((packed >> 8) & 0xffu), int((packed >> 16) & 0xffu));

    // The zoom-17 tile over the quad's center, and the center's pixel in it.
    const GeoFrame &frame = *h.globe->frame();
    double lon = 0.0;
    double lat = 0.0;
    QVERIFY(frame.canvasToGeodetic(kFreeX, kFreeY, lon, lat));
    const TileBounds b = TilePyramid::bounds(TilePyramid::tileAt(lon, lat, 17));
    const auto mercator = [](double latDeg) { return std::asinh(std::tan(latDeg * kDegree)); };
    const QPoint pixel(
        int((lon - b.west) / (b.east - b.west) * 256.0),
        int((mercator(b.north) - mercator(lat)) / (mercator(b.north) - mercator(b.south)) * 256.0));
    // Whether a drawn imagery layer paints the cell's color there.
    const auto paintsTheCell = [&] {
        const QList<BasemapTileSource::Layer> layers = h.globe->imagery()->layers();
        for (const BasemapTileSource::Layer &layer : layers) {
            if (!layer.render || layer.mask)
                continue;
            const QColor c = layer.render(b, 256).pixelColor(pixel);
            if (c.alpha() > 0 && std::abs(c.red() - cell.red()) <= 6 &&
                std::abs(c.green() - cell.green()) <= 6 && std::abs(c.blue() - cell.blue()) <= 6)
                return true;
        }
        return false;
    };
    // No terrain mask in any placement: at the bed the terrain stays where it is, so where the
    // bed differs from it the difference shows (owner 2026-12-10); on the ground the decal paints
    // the cells onto it (M5).
    const auto maskOpacity = [&] {
        const QList<BasemapTileSource::Layer> layers = h.globe->imagery()->layers();
        for (const BasemapTileSource::Layer &layer : layers)
            if (layer.mask)
                return layer.opacity;
        return -1.0;
    };
    QTest::qWait(50); // the imagery sync runs on a zero timer
    QCOMPARE(maskOpacity(), -1.0);
    QVERIFY2(!paintsTheCell(), "the imagery paints the 3D mesh's cell");
    QVERIFY2(h.globe->sceneItem()->mesh() == h.globe->mesh(), "the cells are not drawn in 3D");
    QVERIFY2(!h.globe->mesh()->skirt.empty(), "no skirt at the bed");
    // Near the quad, so that 2D's on-screen gate shows its vertex markers.
    Vec3d quad;
    QVERIFY(frame.canvasToWorld(kFreeX, kFreeY, 3.0, quad));
    h.globe->camera()->lookAt(quad, 120.0, 0.0, 30.0);
    QTRY_VERIFY2(h.globe->meshVertices() && h.globe->meshVertices()->count > 0,
                 "no vertex markers near the quad at its bed");

    display->setMeshPlacement(MeshPlacement::Draped);
    QTRY_VERIFY2(h.globe->heightField().meshOnGround(),
                 "Draped does not put the mesh on the ground");
    QTRY_VERIFY2(h.globe->mesh() && h.globe->mesh()->onGround,
                 "Draped does not put the snapshot on the ground");
    QTRY_COMPARE(maskOpacity(), -1.0); // M5: no mask on the ground
    QVERIFY2(!paintsTheCell(), "the imagery paints the cell on the ground");
    QVERIFY2(h.globe->sceneItem()->mesh() == h.globe->mesh(),
             "the cells are not drawn in 3D on the ground");
    QVERIFY2(h.globe->mesh()->skirt.empty(), "a skirt on the ground");
    QTRY_VERIFY2(h.globe->meshVertices() && h.globe->meshVertices()->count > 0,
                 "the vertex markers are gone on the ground");

    display->setMeshPlacement(MeshPlacement::AtBed);
    QTRY_VERIFY2(!h.globe->heightField().meshOnGround(),
                 "At bed elevations keeps the mesh on the ground");
    QTRY_VERIFY2(h.globe->mesh() && !h.globe->mesh()->onGround,
                 "At bed elevations keeps the snapshot on the ground");
    QTest::qWait(50);
    QCOMPARE(maskOpacity(), -1.0);
    QVERIFY2(!paintsTheCell(), "the imagery paints the cell at the bed");
    QVERIFY2(h.globe->sceneItem()->mesh() == h.globe->mesh(), "At bed elevations draws no 3D cell");
    QVERIFY2(!h.globe->mesh()->skirt.empty(), "no skirt at the bed");

    // A terrain arrives whose minimum is the datum already (the bed's 3 m): only the surface's
    // kind changes, and the document's first terrain, now its ground, must take the mesh on it.
    display->setMeshPlacement(MeshPlacement::AtBed);
    QTRY_VERIFY(!h.globe->heightField().meshOnGround());
    const double datum = h.globe->heightField().baseHeight();
    QCOMPARE(datum, 3.0);
    const QString dem = writeGround(QStringLiteral("ground_at_datum_3857.tif"),
                                    [datum](double, double) { return datum; });
    QVERIFY(!dem.isEmpty());
    auto *ground = new GISRasterLayer(dem, h.ws);
    h.canvas->addLayer(ground, false);
    h.window->setActiveTerrain(ground, false);
    QTRY_VERIFY2(h.globe->heightField().kind() == HeightField::SurfaceKind::Terrain,
                 "the DEM never became the surface");
    QCOMPARE(h.globe->heightField().baseHeight(), datum);
    QVERIFY(display->heightSource() == HeightSource::Terrain);
    QVERIFY(display->meshPlacement() == MeshPlacement::Draped);
    QTRY_VERIFY2(h.globe->heightField().meshOnGround(), "the mesh is not on the first terrain");
    QTRY_VERIFY2(h.globe->mesh() && h.globe->mesh()->onGround,
                 "the first terrain does not take the snapshot on it");
    QTRY_COMPARE(maskOpacity(), -1.0); // M5: no mask on the ground
    QVERIFY2(!paintsTheCell(), "the imagery paints the cell on the terrain");
    QVERIFY2(h.globe->sceneItem()->mesh() == h.globe->mesh(),
             "the cells are not drawn in 3D on the terrain");
    QVERIFY2(h.globe->mesh()->skirt.empty(), "a skirt on the terrain");
}

void TestGlobeNetworkView::aClickOnThePipeSelectsThePipe()
{
    // Owner 2026-12-08 (Bellinge, At inverts): link selection "invariably selects nodes
    // sometimes". The Select tool took the 3D view's point on the pipe, then searched the map
    // around it, where a node within the click tolerance always wins over a link (2D rule): a
    // click on the pipe beside a manhole selected the manhole. P4.8 R29: the view names the
    // object it drew under the pixel.
    Harness h;
    QVERIFY(h.open());
    const QString dem =
        writeGround(QStringLiteral("ground_3857.tif"), [](double, double) { return kGround; });
    QVERIFY(!dem.isEmpty());
    QVERIFY2(h.loadTerrain(dem, 0.0, 45.0), "the DEM never reached the 3D view");
    QTRY_VERIFY(h.globe->network() && h.globe->network()->elevated);
    SWMMModelLayer *model = h.window->modelLayer();
    auto *select = h.tool<OpenSWMMVisMapToolSelect>();
    QVERIFY(select);
    h.window->activateSelectTool();
    QCOMPARE(h.canvas->activeTool(), static_cast<OpenSWMMVisMapTool *>(select));

    const GeoFrame &frame = *h.globe->frame();
    const CameraView view = h.globe->camera()->view();
    const auto pixelOf = [&](double x, double y, double height) -> std::optional<QPoint> {
        Vec3d world;
        if (!frame.canvasToWorld(x, y, height, world))
            return std::nullopt;
        const std::optional<QPointF> p = view.pixelAt(world);
        if (!p || !h.globe->rect().contains(p->toPoint()))
            return std::nullopt;
        return QPoint(int(std::lround(p->x())), int(std::lround(p->y())));
    };
    // C2's axis 2 m from J2: outside J2's body (0.625 m radius), well inside the 2D tolerance.
    constexpr double kBesideJ2 = 2.0;
    const std::optional<QPoint> onPipe =
        pixelOf(kJ2X + kBesideJ2, kC2Y, 9.0 - kBesideJ2 / (kO1X - kJ2X) + 0.5);
    const std::optional<QPoint> onGlyph = pixelOf(kJ2X, kC2Y, kGround);
    const std::optional<QPoint> onGround = pixelOf(kC2X, kC2Y + 60.0, kGround);
    QVERIFY(onPipe && onGlyph && onGround);

    model->clearSelection();
    click(select, *onPipe);
    QTRY_COMPARE(model->selectedElementNames(), QStringList{QStringLiteral("C2")});
    // J2's glyph, on the ground over it, still selects J2; bare ground clears the selection.
    click(select, *onGlyph);
    QTRY_COMPARE(model->selectedElementNames(), QStringList{QStringLiteral("J2")});
    click(select, *onGround);
    QTRY_VERIFY(model->selectedElementNames().isEmpty());
}

/*! Owner 2026-12-09 (Identify on the ribbon): in 3D, Identify names what the view drew under the
 *  pixel, as Select does (R29), with the attributes a selection shows: a click on the pipe beside
 *  a manhole names the pipe, not the manhole the map search around that point would find. */
void TestGlobeNetworkView::identifyNamesThePipeUnderThePixel()
{
    Harness h;
    QVERIFY(h.open());
    const QString dem =
        writeGround(QStringLiteral("ground_3857.tif"), [](double, double) { return kGround; });
    QVERIFY(!dem.isEmpty());
    QVERIFY2(h.loadTerrain(dem, 0.0, 45.0), "the DEM never reached the 3D view");
    QTRY_VERIFY(h.globe->network() && h.globe->network()->elevated);
    SWMMModelLayer *model = h.window->modelLayer();
    OpenSWMMVisMapToolIdentify identify(h.canvas);
    QList<IdentifyResult> got;
    connect(&identify, &OpenSWMMVisMapToolIdentify::identifyResult, &identify,
            [&](const QList<IdentifyResult> &results) { got = results; });
    h.canvas->setActiveTool(&identify);

    const GeoFrame &frame = *h.globe->frame();
    const CameraView view = h.globe->camera()->view();
    Vec3d world;
    // C2's axis 2 m from J2, as aClickOnThePipeSelectsThePipe.
    constexpr double kBesideJ2 = 2.0;
    QVERIFY(
        frame.canvasToWorld(kJ2X + kBesideJ2, kC2Y, 9.0 - kBesideJ2 / (kO1X - kJ2X) + 0.5, world));
    const std::optional<QPointF> onPipe = view.pixelAt(world);
    QVERIFY(onPipe && h.globe->rect().contains(onPipe->toPoint()));

    click(&identify, QPoint(int(std::lround(onPipe->x())), int(std::lround(onPipe->y()))));
    QTRY_VERIFY(!got.isEmpty());
    std::optional<QVariantMap> feature;
    for (const IdentifyResult &result : got)
        if (result.layerName == model->name() && !result.features.isEmpty())
            feature = result.features.first();
    QVERIFY2(feature, "identify in 3D reported nothing for the model");
    QCOMPARE(feature->value(QStringLiteral("Type")).toString(), QStringLiteral("Link"));
    QCOMPARE(feature->value(QStringLiteral("Name")).toString(), QStringLiteral("C2"));
    QVERIFY2(model->selectedElementNames().isEmpty(), "Identify selected the pipe");
    h.canvas->setActiveTool(nullptr);
}

/*! T3b (owner 2026-12-14): a storage unit with a footprint is a prism on it among the network's
 *  solids, so a click on the prism selects the storage unit, as a click on a pipe selects the
 *  pipe (R29): here on the L's arm, 120 m from S1's glyph, beyond any map search around the
 *  point. S1 (invert 10 m, rim 13 m) lies under the 30 m DEM: the prism is picked through the
 *  ground as a buried pipe is. */
void TestGlobeNetworkView::aClickOnTheStoragePrismSelectsTheStorage()
{
    constexpr double kArmX = 1160750.0; ///< In the L's lower arm (scene_network_storage_footprint).
    constexpr double kArmY = 7429750.0;
    constexpr double kS1X = 1160900.0;
    constexpr double kS1Y = 7429900.0;
    Harness h;
    QVERIFY(h.open(fixture(QStringLiteral("scene_network_storage_footprint.inp"))));
    const QString dem =
        writeGround(QStringLiteral("ground_3857.tif"), [](double, double) { return kGround; });
    QVERIFY(!dem.isEmpty());
    QVERIFY2(h.loadTerrain(dem, 0.0, 45.0), "the DEM never reached the 3D view");
    QTRY_VERIFY(h.globe->network() && h.globe->network()->elevated);
    SWMMModelLayer *model = h.window->modelLayer();
    auto *select = h.tool<OpenSWMMVisMapToolSelect>();
    QVERIFY(select);
    h.window->activateSelectTool();
    QCOMPARE(h.canvas->activeTool(), static_cast<OpenSWMMVisMapTool *>(select));

    const GeoFrame &frame = *h.globe->frame();
    SceneCameraModel *camera = h.globe->camera();
    Vec3d target;
    QVERIFY(frame.canvasToWorld(0.5 * (kArmX + kS1X), 0.5 * (kArmY + kS1Y), kGround, target));
    camera->lookAt(target, 500.0, 0.0, 30.0);
    const CameraView view = camera->view();
    const auto pixelOf = [&](double x, double y, double height) -> std::optional<QPoint> {
        Vec3d world;
        if (!frame.canvasToWorld(x, y, height, world))
            return std::nullopt;
        const std::optional<QPointF> p = view.pixelAt(world);
        if (!p || !h.globe->rect().contains(p->toPoint()))
            return std::nullopt;
        return QPoint(int(std::lround(p->x())), int(std::lround(p->y())));
    };
    const std::optional<QPoint> onArm = pixelOf(kArmX, kArmY, 13.0);
    const std::optional<QPoint> onGlyph = pixelOf(kS1X, kS1Y, kGround);
    QVERIFY(onArm && onGlyph);
    QVERIFY2(QLineF(*onArm, *onGlyph).length() > 40.0, "the arm is by S1's glyph");

    model->clearSelection();
    click(select, *onArm);
    QTRY_COMPARE(model->selectedElementNames(), QStringList{QStringLiteral("S1")});
}

/*! 3D globe viewer P4 sub-plan R30: the 3D view takes its sun from Preferences > 3D View at
 *  construction and whenever the preference changes; R38: its brightness too. */
void TestGlobeNetworkView::lightingFollowsThePreferences()
{
    PreferencesManager *prefs = PreferencesManager::instance();
    prefs->setSunAzimuth(120.0);
    prefs->setSunAltitude(30.0);
    prefs->setShadingStrength(0.4);
    prefs->setSunBrightness(1.2);
    Harness h;
    QVERIFY(h.open());
    GlobeSceneItem *item = h.globe->sceneItem();
    QVERIFY(item);
    QCOMPARE(item->lighting().sunAzimuth, 120.0);
    QCOMPARE(item->lighting().sunAltitude, 30.0);
    QCOMPARE(item->lighting().shadingStrength, 0.4);
    QCOMPARE(item->lighting().brightness, 1.2);
    prefs->setSunAzimuth(200.0);
    prefs->setShadingStrength(1.0);
    QCOMPARE(item->lighting().sunAzimuth, 200.0);
    QCOMPARE(item->lighting().sunAltitude, 30.0);
    QCOMPARE(item->lighting().shadingStrength, 1.0);
    prefs->setSunBrightness(0.8);
    QCOMPARE(item->lighting().brightness, 0.8);
    prefs->resetLighting();
    QCOMPARE(item->lighting().sunAzimuth, 315.0);
    QCOMPARE(item->lighting().brightness, 1.0);
}

void TestGlobeNetworkView::profilePicksShowInThe3DView()
{
    // R35 (owner 2026-12-08: "for the profile plotting in 1d, selecting the nodes does not render
    // selected nodes"): the profile tool's end-node halo shows in the 3D view as on the 2D map.
    // A tilted view whose top edge is sky, as the owner's views are.
    Harness h;
    QVERIFY(h.open());
    const GeoFrame &frame = *h.globe->frame();
    SceneCameraModel *camera = h.globe->camera();
    // Datum: without a DEM the network stands at its inverts on the plane at 8 m (O1's invert);
    // J2's glyph is on its rim, 12 m.
    Vec3d target;
    QVERIFY(frame.canvasToWorld(kC2X, kC2Y, 8.0, target));
    camera->setMode(SceneCameraModel::Mode::Perspective);
    camera->lookAt(target, 400.0, 0.0, 80.0);
    QVERIFY2(!camera->worldAt(QPointF(1.0, 1.0)), "the view's top-left corner is not sky");
    Vec3d j2;
    QVERIFY(frame.canvasToWorld(kJ2X, kC2Y, 12.0, j2));
    const std::optional<QPointF> at = camera->view().pixelAt(j2);
    QVERIFY(at);
    const QPoint pixel(int(std::lround(at->x())), int(std::lround(at->y())));

    SceneOverlayWidget *overlay = h.globe->sceneOverlay();
    QVERIFY(overlay);
    // The overlay's pixels around J2 (out to the halo's radius and its pen).
    const auto inked = [&] {
        QImage image(overlay->size(), QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        overlay->render(&image, QPoint(), QRegion(), QWidget::DrawChildren);
        const QRect box = QRect(pixel - QPoint(16, 16), QSize(33, 33)).intersected(image.rect());
        int count = 0;
        for (int y = box.top(); y <= box.bottom(); ++y)
            for (int x = box.left(); x <= box.right(); ++x)
                if (qAlpha(image.pixel(x, y)) > 64)
                    ++count;
        return count;
    };

    h.window->activateSelectProfileTool();
    OpenSWMMVisMapToolSelectProfile *tool = h.window->selectProfileTool();
    QVERIFY(tool);
    QCOMPARE(h.globe->activeTool(), static_cast<OpenSWMMVisMapTool *>(tool));
    const int before = inked();
    QSignalSpy status(tool, &OpenSWMMVisMapToolSelectProfile::statusMessageChanged);
    click(tool, pixel);
    QVERIFY(!status.isEmpty());
    QVERIFY2(status.last().at(0).toString().startsWith(QStringLiteral("Start node captured")),
             qPrintable(
                 QStringLiteral("a click on J2 says \"%1\"").arg(status.last().at(0).toString())));
    const int captured = inked();
    QVERIFY2(captured > before + 20,
             qPrintable(QStringLiteral("J2's start halo is not painted (%1 pixels, %2 before)")
                            .arg(captured)
                            .arg(before)));

    // Another tool: the profile selection and its halo go.
    h.window->activateSelectTool();
    QVERIFY2(inked() <= before, "the start halo stays after the profile tool is left");
}

void TestGlobeNetworkView::surchargeConesFollowTheResults()
{
    // R40: with the results of scene_network_surcharge.inp shown, the 3D view stands a cone on J1
    // while the step holds its head at its rim (period 2, as the profile plot's flooding glyph;
    // owner 2026-12-12) and none otherwise (at 3 to 6 its head is over its crown and under its
    // rim: the engine's surcharge, no cone), and hands the cones to its scene item; the results
    // layer's "Surcharge (3D)" row hides them and is saved with the layer's other rows.
    const QString folder = outputDir() + QStringLiteral("/surcharge");
    QVERIFY(QDir().mkpath(folder));
    const QString inp = folder + QStringLiteral("/scene_network_surcharge.inp");
    QFile::remove(inp);
    QVERIFY(QFile::copy(fixture(QStringLiteral("scene_network_surcharge.inp")), inp));
    const QString out = folder + QStringLiteral("/scene_network_surcharge.out");
    QCOMPARE(swmm_engine_run(
                 inp.toUtf8().constData(),
                 (folder + QStringLiteral("/scene_network_surcharge.rpt")).toUtf8().constData(),
                 out.toUtf8().constData(), nullptr),
             0);

    Harness h;
    QVERIFY(h.open(inp));
    SWMMModelLayer *model = h.window->modelLayer();
    auto *results = new SWMMResultsLayer(out, model, h.ws);
    QList<QString> warnings, errors;
    QVERIFY2(results->openResults(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    h.canvas->addLayer(results, true);
    auto *row = results->surchargeSublayer();
    QVERIFY(row && results->sublayers().contains(row));
    // Owner 2026-12-09: a new results layer's cones are 8 px across the base and 10 px tall.
    QVERIFY(row->surchargeStyle());
    QCOMPARE(row->surchargeStyle()->baseSize(), 8.0);
    QCOMPARE(row->surchargeStyle()->height(), 10.0);
    QCOMPARE(row->id(), QStringLiteral("results.surcharge3d"));

    // The names of the nodes the view's cones stand on; "none" without a snapshot.
    const auto conesOn = [&]() -> QString {
        const std::shared_ptr<const SurchargeSnapshot> surcharge = h.globe->surcharge();
        const std::shared_ptr<const NetworkSnapshot> network = h.globe->network();
        if (!surcharge || !network || surcharge->networkRevision != network->revision)
            return QStringLiteral("none");
        if (h.globe->sceneItem()->surcharge() != surcharge)
            return QStringLiteral("not handed to the scene item");
        QStringList names;
        for (const SurchargeChunk &chunk : surcharge->chunks)
            for (const quint32 feature : chunk.features)
                names << featureName(*model, network->features[feature]);
        names.sort();
        return names.join(QLatin1Char(','));
    };
    results->setCurrentTimeStep(2);
    QVERIFY2(QTest::qWaitFor([&] { return conesOn() == QLatin1String("J1"); }, 5000),
             qPrintable(conesOn()));
    results->setCurrentTimeStep(5);
    QVERIFY2(QTest::qWaitFor([&] { return conesOn().isEmpty(); }, 5000), qPrintable(conesOn()));
    results->setCurrentTimeStep(12);
    QVERIFY2(QTest::qWaitFor([&] { return conesOn().isEmpty(); }, 5000), qPrintable(conesOn()));
    results->setCurrentTimeStep(2);
    QVERIFY2(QTest::qWaitFor([&] { return conesOn() == QLatin1String("J1"); }, 5000),
             qPrintable(conesOn()));

    // R40b: the row's style rebuilds them. Flooding: J1 floods at step 2 only; the color follows.
    auto *style = row->surchargeStyle();
    QVERIFY(style);
    results->setCurrentTimeStep(5);
    QVERIFY2(QTest::qWaitFor([&] { return conesOn().isEmpty(); }, 5000), qPrintable(conesOn()));
    style->setRule(OpenSWMM::Render::SurchargeStyle::Flooding);
    results->setCurrentTimeStep(2);
    QVERIFY2(QTest::qWaitFor([&] { return conesOn() == QLatin1String("J1"); }, 5000),
             qPrintable(conesOn()));
    style->setColor(QColor(0, 0, 255));
    QVERIFY(QTest::qWaitFor(
        [&] {
            const auto surcharge = h.globe->surcharge();
            return surcharge && surcharge->count == 1 &&
                   surcharge->chunks.front().cones.front().color == pack(QColor(0, 0, 255));
        },
        5000));
    style->setRule(OpenSWMM::Render::SurchargeStyle::Surcharged);
    style->setColor(surchargeConeColor());
    results->setCurrentTimeStep(2);
    QVERIFY2(QTest::qWaitFor([&] { return conesOn() == QLatin1String("J1"); }, 5000),
             qPrintable(conesOn()));

    // The row hides them, and its state is saved by its id.
    row->setVisible(false);
    QVERIFY(QTest::qWaitFor([&] { return !h.globe->surcharge(); }, 5000));
    QVERIFY(!h.globe->sceneItem()->surcharge());
    const QJsonObject saved = OpenSWMM::Render::ISublayerHost::saveSublayersToJson(*results);
    row->setVisible(true);
    QVERIFY2(QTest::qWaitFor([&] { return conesOn() == QLatin1String("J1"); }, 5000),
             qPrintable(conesOn()));
    OpenSWMM::Render::ISublayerHost::loadSublayersFromJson(*results, saved);
    QVERIFY(!row->isVisible());
    QVERIFY(QTest::qWaitFor([&] { return !h.globe->surcharge(); }, 5000));
}

void TestGlobeNetworkView::pipeFullnessFollowsTheResults()
{
    // Owner 2026-12-09 (PF6): with the results of scene_network_surcharge.inp shown and the
    // network at its inverts, the 3D view builds the water in the tubes at the results' step
    // (what buildPipeFullness() gives on the view's network at that step) and hands it to its
    // scene item; the "Pipe fullness (3D)" row hidden, or the network on the surface (no tubes),
    // there is none; the row's state is saved by its id.
    const QString folder = outputDir() + QStringLiteral("/fullness");
    QVERIFY(QDir().mkpath(folder));
    const QString inp = folder + QStringLiteral("/scene_network_surcharge.inp");
    QFile::remove(inp);
    QVERIFY(QFile::copy(fixture(QStringLiteral("scene_network_surcharge.inp")), inp));
    const QString out = folder + QStringLiteral("/scene_network_surcharge.out");
    QCOMPARE(swmm_engine_run(
                 inp.toUtf8().constData(),
                 (folder + QStringLiteral("/scene_network_surcharge.rpt")).toUtf8().constData(),
                 out.toUtf8().constData(), nullptr),
             0);

    Harness h;
    QVERIFY(h.open(inp));
    const QString dem =
        writeGround(QStringLiteral("ground_3857.tif"), [](double, double) { return kGround; });
    QVERIFY(!dem.isEmpty());
    QVERIFY2(h.loadTerrain(dem, 0.0, 45.0), "the DEM never reached the 3D view");
    QTRY_VERIFY(h.globe->network() && h.globe->network()->elevated);
    SWMMModelLayer *model = h.window->modelLayer();
    auto *results = new SWMMResultsLayer(out, model, h.ws);
    QList<QString> warnings, errors;
    QVERIFY2(results->openResults(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    h.canvas->addLayer(results, true);
    auto *row = results->pipeFullnessSublayer();
    QVERIFY(row && row->isVisible());

    // "fills/grade line pieces" of what the view drew, or why there is nothing to compare.
    const auto drawn = [&]() -> QString {
        const std::shared_ptr<const PipeFullnessSnapshot> fullness = h.globe->fullness();
        const std::shared_ptr<const NetworkSnapshot> network = h.globe->network();
        if (!fullness || !network)
            return QStringLiteral("none");
        if (fullness->networkRevision != network->revision)
            return QStringLiteral("built on another network");
        if (h.globe->sceneItem()->fullness() != fullness)
            return QStringLiteral("not handed to the scene item");
        return QStringLiteral("%1/%2").arg(fullness->fillCount).arg(fullness->hglCount);
    };
    // The same of buildPipeFullness() on the view's network at the step (the counts do not
    // depend on the relief).
    const auto expected = [&]() -> QString {
        const std::shared_ptr<const NetworkSnapshot> network = h.globe->network();
        const auto fullness =
            network ? buildPipeFullness(*results, *network, *h.globe->frame(), nullptr) : nullptr;
        return fullness ? QStringLiteral("%1/%2").arg(fullness->fillCount).arg(fullness->hglCount)
                        : QStringLiteral("none");
    };
    QVERIFY2(QTest::qWaitFor([&] { return h.globe->fullness() != nullptr; }, 5000),
             qPrintable(drawn()));
    for (const int step : {3, 12, 5}) {
        const std::shared_ptr<const PipeFullnessSnapshot> before = h.globe->fullness();
        results->setCurrentTimeStep(step);
        QVERIFY2(QTest::qWaitFor([&] { return h.globe->fullness() != before; }, 5000),
                 qPrintable(QStringLiteral("step %1: not rebuilt").arg(step)));
        QCOMPARE(drawn(), expected());
        if (step == 3) { // J1 over its 11.5 m crown (R40), so over C1's 11 m crown there
            QVERIFY(h.globe->fullness()->fillCount > 0);
            QVERIFY(h.globe->fullness()->hglCount > 0);
        }
    }

    row->setVisible(false);
    QVERIFY(QTest::qWaitFor([&] { return !h.globe->fullness(); }, 5000));
    QVERIFY(!h.globe->sceneItem()->fullness());
    const QJsonObject saved = OpenSWMM::Render::ISublayerHost::saveSublayersToJson(*results);
    row->setVisible(true);
    QVERIFY2(QTest::qWaitFor([&] { return h.globe->fullness() && drawn() == expected(); }, 5000),
             qPrintable(drawn()));
    OpenSWMM::Render::ISublayerHost::loadSublayersFromJson(*results, saved);
    QVERIFY(!row->isVisible());
    QVERIFY(QTest::qWaitFor([&] { return !h.globe->fullness(); }, 5000));
    row->setVisible(true);

    TerrainDisplayModel *display = h.window->terrainDisplay();
    display->setNetworkPlacement(NetworkPlacement::OnSurface);
    QVERIFY(QTest::qWaitFor(
        [&] { return h.globe->network() && !h.globe->network()->elevated && !h.globe->fullness(); },
        5000));
    QVERIFY(!h.globe->sceneItem()->fullness());
    display->setNetworkPlacement(NetworkPlacement::AtInverts);
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     return h.globe->network() && h.globe->network()->elevated &&
                            h.globe->fullness() && drawn() == expected();
                 },
                 5000),
             qPrintable(drawn()));
}

void TestGlobeNetworkView::extrusionFollowsTheProjectView()
{
    // Owner 2026-12-09 (EX5/EX6): the Subcatchments' "Extrusion (3D)" in the project's 3D view.
    // On the flat 30 m DEM S1's prism stands on the ground, its cap at the style's height, and is
    // handed to the scene item; the pixel at the cap's middle picks S1 at the inverts and on the
    // surface; with the Result source a step changes the heights, never the geometry; off, it
    // goes.
    constexpr double kS1X = 1160875.0; ///< S1's middle (scene_network.inp).
    constexpr double kS1Y = 7429875.0;
    const QString folder = outputDir() + QStringLiteral("/extrusion");
    QVERIFY(QDir().mkpath(folder));
    const QString inp = folder + QStringLiteral("/scene_network_subcatchments.inp");
    const QString out = folder + QStringLiteral("/scene_network_subcatchments.out");
    {
        QFile source(fixture(QStringLiteral("scene_network.inp")));
        QVERIFY(source.open(QIODevice::ReadOnly));
        QByteArray text = source.readAll();
        QVERIFY(text.contains("[REPORT]\n"));
        // The engine writes the subcatchments' series only then.
        text.replace("[REPORT]\n", "[REPORT]\nSUBCATCHMENTS ALL\n");
        QFile copy(inp);
        QVERIFY(copy.open(QIODevice::WriteOnly | QIODevice::Truncate));
        QCOMPARE(copy.write(text), qint64(text.size()));
    }
    QCOMPARE(swmm_engine_run(
                 inp.toUtf8().constData(),
                 (folder + QStringLiteral("/scene_network_subcatchments.rpt")).toUtf8().constData(),
                 out.toUtf8().constData(), nullptr),
             0);

    Harness h;
    QVERIFY(h.open(inp));
    const QString dem =
        writeGround(QStringLiteral("ground_3857.tif"), [](double, double) { return kGround; });
    QVERIFY(!dem.isEmpty());
    QVERIFY2(h.loadTerrain(dem, 0.0, 45.0), "the DEM never reached the 3D view");
    QCOMPARE(h.globe->sceneItem()->display().exaggeration, 1.0);
    SWMMModelLayer *model = h.window->modelLayer();
    QVERIFY(!h.globe->extrusion());
    SWMMElementSymbol symbol = model->subcatchmentSymbol();
    symbol.extrusionEnabled = true;
    model->setSubcatchmentSymbol(symbol);

    // Empty when S1's prism stands on the tiles' ground and the scene item has it; else why not.
    const auto standing = [&]() -> QString {
        const std::shared_ptr<const ExtrusionSnapshot> geometry = h.globe->extrusion();
        const std::shared_ptr<const ExtrusionValuesSnapshot> values = h.globe->extrusionValues();
        if (!geometry || !values)
            return QStringLiteral("no prism");
        if (values->geometryRevision != geometry->revision)
            return QStringLiteral("values of another geometry");
        if (h.globe->sceneItem()->extrusion() != geometry ||
            h.globe->sceneItem()->extrusionValues() != values)
            return QStringLiteral("not handed to the scene item");
        if (geometry->features.size() != 1)
            return QStringLiteral("%1 prisms").arg(geometry->features.size());
        if (std::abs(geometry->features[0].base - kGround) > 0.5)
            return QStringLiteral("base %1").arg(geometry->features[0].base);
        return QString();
    };
    QVERIFY2(QTest::qWaitFor([&] { return standing().isEmpty(); }, 10000), qPrintable(standing()));
    // S1 alone: the area's range is its own value, so it rises to the maximum (50 m).
    QVERIFY2(std::abs(h.globe->extrusionValues()->texels[3] - 50.0f) < 1e-3f,
             qPrintable(QString::number(h.globe->extrusionValues()->texels[3])));

    // EX6: the pixel at the cap's middle picks S1.
    const GeoFrame &frame = *h.globe->frame();
    SceneCameraModel *camera = h.globe->camera();
    const auto pickAtCap = [&]() -> QString {
        const std::shared_ptr<const ExtrusionSnapshot> geometry = h.globe->extrusion();
        const std::shared_ptr<const ExtrusionValuesSnapshot> values = h.globe->extrusionValues();
        if (!geometry || !values || geometry->features.empty())
            return QStringLiteral("no prism");
        Vec3d cap;
        if (!frame.canvasToWorld(kS1X, kS1Y, geometry->features[0].base + values->texels[3], cap))
            return QStringLiteral("off the frame");
        camera->lookAt(cap, 600.0, 0.0, 45.0);
        const std::optional<QPointF> pixel = camera->pixelAt(cap);
        if (!pixel)
            return QStringLiteral("off screen");
        const std::optional<MapSurfacePick> pick = h.globe->pickFeatureAt(pixel->toPoint());
        return pick ? pick->elementType + QLatin1Char(':') + pick->name : QStringLiteral("nothing");
    };
    QCOMPARE(pickAtCap(), QStringLiteral("Subcatchment:S1"));

    // On the surface the network is rebuilt and the prism with it, on the same ground.
    TerrainDisplayModel *display = h.window->terrainDisplay();
    const quint64 atInverts = h.globe->extrusion()->revision;
    display->setNetworkPlacement(NetworkPlacement::OnSurface);
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     return h.globe->network() && !h.globe->network()->elevated &&
                            h.globe->extrusion() && h.globe->extrusion()->revision != atInverts &&
                            standing().isEmpty();
                 },
                 5000),
             qPrintable(standing()));
    QCOMPARE(pickAtCap(), QStringLiteral("Subcatchment:S1"));

    // The Result source: the results' polygon row's runoff at the step.
    auto *results = new SWMMResultsLayer(out, model, h.ws);
    QList<QString> warnings, errors;
    QVERIFY2(results->openResults(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    h.canvas->addLayer(results, true);
    OpenSWMM::Render::FeatureSublayer *row =
        results->featureSublayer(SWMMModelLayer::CatSubcatchments);
    QVERIFY(row && row->polygonStyle());
    row->setVisible(true);
    row->polygonStyle()->setAttribute(QStringLiteral("runoff"));
    const quint64 attributeSource = h.globe->extrusion()->revision;
    symbol.extrusionSource = 1;
    model->setSubcatchmentSymbol(symbol);
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     return h.globe->extrusion() &&
                            h.globe->extrusion()->revision != attributeSource &&
                            standing().isEmpty();
                 },
                 5000),
             qPrintable(standing()));
    const quint64 geometryRevision = h.globe->extrusion()->revision;
    const int periods = results->totalTimeSteps();
    QVERIFY(periods > 2);
    QVERIFY(results->currentTimeStep() != 1);
    std::set<float> lifts;
    for (int p = 1; p < periods; ++p) {
        const std::shared_ptr<const ExtrusionValuesSnapshot> before = h.globe->extrusionValues();
        results->setCurrentTimeStep(p);
        QVERIFY2(QTest::qWaitFor([&] { return h.globe->extrusionValues() != before; }, 5000),
                 qPrintable(QStringLiteral("step %1: not rebuilt").arg(p)));
        QCOMPARE(h.globe->extrusion()->revision, geometryRevision);
        QVERIFY2(standing().isEmpty(), qPrintable(standing()));
        lifts.insert(h.globe->extrusionValues()->texels[3]);
    }
    QVERIFY2(lifts.size() >= 2, "the runoff never changed the height");

    symbol.extrusionEnabled = false;
    model->setSubcatchmentSymbol(symbol);
    QVERIFY(QTest::qWaitFor([&] { return !h.globe->extrusion() && !h.globe->extrusionValues(); },
                            5000));
    QVERIFY(!h.globe->sceneItem()->extrusion());
    QVERIFY(!h.globe->sceneItem()->extrusionValues());
}

/*!
 * \brief Phase E (owner 2026-12-09: every symbology option applies in 3D): for each of the 14
 *        kinds and every Q_PROPERTY of its SwmmElementSymbolAdapter, a change through the adapter
 *        changes what the 3D view draws: the network snapshot (segments, markers, arrows) or the
 *        overlay's labels. A property with no 3D meaning for the kind sits in allowedReason() with
 *        its reason; an unlisted one that changes nothing fails. The matrix goes to
 *        tests/output/globe3d/p6/styles/style-matrix-3d.txt for the owner.
 */
void TestGlobeNetworkView::everyStylePropertyReachesThe3DView_data()
{
    // One row per kind: each has its own project window and its own 30 s QTEST_FUNCTION_TIMEOUT
    // budget, and one kind's misses do not hide the others'.
    QTest::addColumn<QString>("routingId");
    QTest::addColumn<QString>("kindName");
    QTest::addColumn<QString>("feature"); // one of the kind in the fixture, for its label; none: ""
    struct Row {
        const char *tag;
        const char *routingId;
        const char *name;
        const char *feature;
    };
    static constexpr Row kRows[] = {
        {"junctions", "model.junctions", "Junctions", "J2"},
        {"inletjunctions", "model.inletjunctions", "Inlet junctions", "IJ1"},
        {"virtualjunctions", "model.virtualjunctions", "Virtual junctions", "VJ1"},
        {"outfalls", "model.outfalls", "Outfalls", "O1"},
        {"storage", "model.storage", "Storage units", "ST2"},
        {"dividers", "model.dividers", "Dividers", "DV1"},
        {"conduits", "model.conduits", "Conduits", "C2"},
        {"pumps", "model.pumps", "Pumps", "P1"},
        {"orifices", "model.orifices", "Orifices", "OR1"},
        {"weirs", "model.weirs", "Weirs", "W1"},
        {"outlets", "model.outlets", "Outlets", "OT1"},
        {"inletconnectors", "model.inletconnectors", "Inlet connectors", ""},
        {"subcatchments", "model.subcatchments", "Subcatchments", "S2"},
        {"raingages", "model.raingages", "Rain gages", "G1"}};
    for (const Row &row : kRows)
        QTest::newRow(row.tag) << QString::fromLatin1(row.routingId)
                               << QString::fromLatin1(row.name) << QString::fromLatin1(row.feature);
}

void TestGlobeNetworkView::everyStylePropertyReachesThe3DView()
{
    QFETCH(QString, routingId);
    QFETCH(QString, kindName);
    QFETCH(QString, feature);
    const QByteArray routingIdBytes = routingId.toLatin1();
    const QByteArray kindNameBytes = kindName.toLatin1();
    const QByteArray featureBytes = feature.toLatin1();
    struct Kind {
        const char *routingId;
        const char *name;
        const char *feature; ///< One of the kind in the fixture, for its label; none: "".
    };
    const Kind kind{routingIdBytes.constData(), kindNameBytes.constData(),
                    featureBytes.constData()};
    // The first row starts the matrix; the others append their kind.
    const bool firstRow = routingId == QLatin1String("model.junctions");

    const QString inp = writeStyleMatrixModel();
    QVERIFY2(!inp.isEmpty(), "the style matrix model was not written");
    Harness h;
    QVERIFY(h.open(inp));
    const QString dem =
        writeGround(QStringLiteral("ground_3857.tif"), [](double, double) { return kGround; });
    QVERIFY(!dem.isEmpty());
    QVERIFY2(h.loadTerrain(dem, 0.0, 45.0), "the DEM never reached the 3D view");
    SWMMModelLayer *model = h.window->modelLayer();
    SceneOverlayWidget *overlay = h.globe->sceneOverlay();
    QVERIFY(overlay);
    // The kinds' own label toggles decide (the layer's switch would label every kind).
    model->setShowLabels(false);
    QTRY_VERIFY(h.globe->network() && h.globe->network()->elevated);

    // The label pixels painted within 60 x 30 px of where the painter puts the feature's label
    // (a node's position, a two-vertex link's midpoint, a gage's own position: elementPosition()
    // documents that a gage answers with the same-index node's); when that is not a visible pixel
    // of the view, which gate hides it.
    const auto labelInk = [&](const char *feature, bool gage, bool link) -> QString {
        double x = 0.0;
        double y = 0.0;
        if (!*feature)
            return QStringLiteral("no feature");
        if (gage) {
            if (!model->cachedGageCoord(0, &x, &y))
                return QStringLiteral("no gage position");
        } else if (link) {
            SWMMModelLayer::Category category = SWMMModelLayer::CatConduits;
            int row = -1;
            if (!model->findObjectLocation(QLatin1String(feature), &category, &row))
                return QStringLiteral("no link");
            const QVector<QPointF> polyline =
                model->cachedLinkPolyline(model->soaIndexAt(category, row));
            if (polyline.size() < 2)
                return QStringLiteral("no link polyline");
            const QPointF mid = 0.5 * (polyline.first() + polyline.last());
            x = mid.x();
            y = mid.y();
        } else if (!model->elementPosition(QLatin1String(feature), &x, &y)) {
            return QStringLiteral("no position");
        }
        const int missing = h.loadDeepestTiles();
        const std::optional<QPointF> anchor = h.globe->visiblePixel(x, y);
        if (!anchor) {
            // visiblePixel's gates, one by one, over the same cached tiles.
            const GeoFrame &frame = *h.globe->frame();
            HeightField heights;
            heights.setProvider(h.globe->terrain());
            double lon = 0.0;
            double lat = 0.0;
            const double height =
                frame.canvasToGeodetic(x, y, lon, lat) ? heights.heightAt(lon, lat) : -1.0;
            Vec3d world;
            if (!frame.canvasToWorld(x, y, height, world))
                return QStringLiteral("hidden: no world point");
            const CameraView view = h.globe->camera()->view();
            const std::optional<QPointF> pixel = view.pixelAt(world);
            QString why = QStringLiteral("hidden at %1,%2 (height %3, %4 tiles missing): ")
                              .arg(x, 0, 'f', 0)
                              .arg(y, 0, 'f', 0)
                              .arg(height, 0, 'f', 2)
                              .arg(missing);
            if (!pixel)
                return why + QStringLiteral("behind the eye");
            why += QStringLiteral("pixel %1,%2 of %3x%4")
                       .arg(pixel->x(), 0, 'f', 0)
                       .arg(pixel->y(), 0, 'f', 0)
                       .arg(h.globe->width())
                       .arg(h.globe->height());
            if (beyondTheHorizon(view, world))
                why += QStringLiteral(", beyond the horizon");
            if (behindTheTerrain(view, frame, heights, world)) {
                Vec3d origin;
                Vec3d direction;
                view.rayAt(*pixel, origin, direction);
                const std::optional<Vec3d> ground = heights.hit(frame, origin, direction);
                why += QStringLiteral(", behind the terrain (hit at %1 m of %2 m, shell top %3 m)")
                           .arg(ground ? (*ground - origin).dot(direction) : -1.0, 0, 'f', 2)
                           .arg((world - origin).dot(direction), 0, 'f', 2)
                           .arg(heights.maxHeight(), 0, 'f', 2);
            }
            return why;
        }
        QImage image(overlay->size(), QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        overlay->render(&image, QPoint(), QRegion(), QWidget::DrawChildren);
        const QRect box =
            QRect(anchor->toPoint() - QPoint(60, 30), QSize(120, 60)).intersected(image.rect());
        int count = 0;
        for (int py = box.top(); py <= box.bottom(); ++py)
            for (int px = box.left(); px <= box.right(); ++px)
                if (qAlpha(image.pixel(px, py)) > 64)
                    ++count;
        return QStringLiteral("ink %1 at pixel %2,%3")
            .arg(count)
            .arg(anchor->x(), 0, 'f', 0)
            .arg(anchor->y(), 0, 'f', 0);
    };

    struct Signature {
        quint64 network = 0;
        quint64 labels = 0;
        quint64 drape = 0;
    };
    const auto signature = [&]() -> Signature {
        h.loadDeepestTiles(); // the labels' visibility reads the cached height tiles
        const std::shared_ptr<const NetworkSnapshot> network = h.globe->network();
        return {network ? hashOf(*network) : 0, hashOfLabels(overlay), hashOfCatchments(*h.globe)};
    };
    // Writes through the adapter and waits for the rebuild the edit announces (B1).
    const auto rebuildAfter = [&](const std::function<void()> &edit) {
        const std::shared_ptr<const NetworkSnapshot> before = h.globe->network();
        const quint64 revision = before ? before->revision : 0;
        edit();
        return QTest::qWaitFor(
            [&] {
                const std::shared_ptr<const NetworkSnapshot> now = h.globe->network();
                return now && now->revision != revision;
            },
            3000);
    };

    // The output root is tests/output/globe3d/p4; the matrix is the P6 round's.
    const QString matrixDir = QDir::cleanPath(
        QDir(QStringLiteral(SWMMVIS_GLOBE_TEST_OUTPUT)).filePath(QStringLiteral("../p6/styles")));
    QDir().mkpath(matrixDir);
    QFile matrix(matrixDir + QStringLiteral("/style-matrix-3d.txt"));
    QVERIFY(matrix.open(QIODevice::WriteOnly | QIODevice::Text |
                        (firstRow ? QIODevice::Truncate : QIODevice::Append)));
    QTextStream out(&matrix);
    if (firstRow)
        out << "3D view style matrix (everyStylePropertyReachesThe3DView, "
            << QDateTime::currentDateTime().toString(Qt::ISODate) << ")\n"
            << "kind | property | reaches | from -> to | note\n"
            << "reaches: network = the network snapshot changed; labels = the overlay's labels "
               "changed; drape = the subcatchment drape changed; none = nothing changed (allowed: "
               "with the reason; UNEXPECTED otherwise)\n";

    QStringList failures;
    int reaching = 0;
    int allowed = 0;
    const QMetaObject &meta = SwmmElementSymbolAdapter::staticMetaObject;
    SwmmElementSymbolAdapter *adapter = model->elementSymbolAdapter(QLatin1String(kind.routingId));
    QVERIFY2(adapter, kind.routingId);
    const SwmmElementSymbolAdapter::KindTraits traits = adapter->kindTraits();
    out << "\n[" << kind.name << "] " << kind.routingId << "\n";

    // Enablers: the dependent properties need their group on; undone after the kind, so one
    // kind's labels do not crowd out (collision pruning) the next kind's.
    QList<std::pair<QByteArray, QVariant>> enabled;
    const auto enable = [&](const char *name, const QVariant &value) {
        if (adapter->property(name) == value)
            return;
        enabled.append({QByteArray(name), adapter->property(name)});
        rebuildAfter([&] { adapter->setProperty(name, value); });
        out << "  (enabler) " << name << " = " << describe(value) << "\n";
    };
    if (traits.labels)
        enable("showLabel", true);
    if (traits.arrows) {
        enable("showArrows", true);
        enable("arrowOnlyWhenFlowPos", false);
    }
    if (traits.groundMarker) {
        enable("showGroundMarker", true);
        enable("groundMarker", int(SWMMElementSymbol::GroundMarker::Ring));
    }
    if (traits.outlineWidth && adapter->property("outlineWidth").toDouble() <= 0.0)
        enable("outlineWidth", 1.5);
    Signature baseline = signature();
    if (traits.labels)
        out << "  (labels) " << kind.feature << ": "
            << labelInk(kind.feature, kind.routingId == QLatin1String("model.raingages"),
                        traits.sizeIsLineWidth)
            << "\n";

    for (int p = meta.propertyOffset(); p < meta.propertyCount(); ++p) {
        const QMetaProperty property = meta.property(p);
        if (!property.isWritable())
            continue;
        const QString name = QLatin1String(property.name());
        const QString reason = allowedReason(traits, name);
        const QVariant original = property.read(adapter);
        // R39: a node's own outline is its glyph's; the Ring on the ground draws its own
        // (groundOutlineColor, groundOutlineWidth), so the outline is checked on the Glyph.
        const bool onGlyph = traits.groundMarker && (name == QLatin1String("outlineColor") ||
                                                     name == QLatin1String("outlineWidth"));
        if (onGlyph) {
            rebuildAfter([&] {
                adapter->setProperty("groundMarker", int(SWMMElementSymbol::GroundMarker::Glyph));
            });
            baseline = signature();
        }
        QString how;
        QString note;
        for (const QVariant &candidate : nudgesFor(property, original)) {
            const bool rebuilt = rebuildAfter([&] { QVERIFY(property.write(adapter, candidate)); });
            const Signature changed = signature();
            QString reaches;
            if (changed.network != baseline.network)
                reaches = QStringLiteral("network");
            if (changed.labels != baseline.labels)
                reaches += (reaches.isEmpty() ? QString() : QStringLiteral("+")) +
                           QStringLiteral("labels");
            if (changed.drape != baseline.drape)
                reaches +=
                    (reaches.isEmpty() ? QString() : QStringLiteral("+")) + QStringLiteral("drape");
            if (!rebuilt)
                note = QStringLiteral("no rebuild was announced");
            rebuildAfter([&] { QVERIFY(property.write(adapter, original)); });
            baseline = signature();
            if (!reaches.isEmpty()) {
                how = reaches;
                note = describe(original) + QStringLiteral(" -> ") + describe(candidate);
                break;
            }
            note = describe(original) + QStringLiteral(" -> ") + describe(candidate) +
                   (rebuilt ? QString() : QStringLiteral(" (no rebuild)"));
        }
        if (onGlyph) {
            rebuildAfter([&] {
                adapter->setProperty("groundMarker", int(SWMMElementSymbol::GroundMarker::Ring));
            });
            baseline = signature();
            note += QStringLiteral(" (on the Glyph ground marker: the Ring draws its own)");
        }
        if (how.isEmpty()) {
            if (reason.isEmpty()) {
                how = QStringLiteral("none UNEXPECTED");
                failures << QStringLiteral("%1.%2").arg(QLatin1String(kind.routingId), name);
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
    for (auto it = enabled.crbegin(); it != enabled.crend(); ++it)
        rebuildAfter([&] { adapter->setProperty(it->first.constData(), it->second); });
    out << "\n"
        << kind.name << ": " << reaching << " properties reach the 3D view, " << allowed
        << " allowed with a reason, " << failures.size() << " unexpected"
        << (failures.isEmpty() ? "" : ": ") << failures.join(", ") << "\n";
    out.flush();
    QVERIFY2(failures.isEmpty(),
             qPrintable(QStringLiteral("no 3D effect: %1 (see %2)")
                            .arg(failures.join(QStringLiteral(", ")), matrix.fileName())));
}

/*! \brief Phase E, results side: a results row's style property with no 3D effect, with the
 *         reason; empty when it must reach the 3D view. */
QString allowedRowReason(OpenSWMM::Render::FeatureSublayer::Archetype archetype,
                         SWMMModelLayer::Category category, const QString &name)
{
    using Archetype = OpenSWMM::Render::FeatureSublayer::Archetype;
    if (archetype == Archetype::Polygon) {
        if (name == QLatin1String("outlineColor") || name == QLatin1String("outlineWidthPx"))
            return QStringLiteral("subcatchment outlines keep the model's style in 3D (R11)");
        if (name == QLatin1String("fillStyle"))
            return QStringLiteral("hatch patterns have no 3D meaning");
    }
    if (category == SWMMModelLayer::CatRainGages &&
        (name == QLatin1String("attribute") || name == QLatin1String("useColorRamp") ||
         name == QLatin1String("sizeChannel")))
        return QStringLiteral("the rain gage row has no result feed");
    return QString();
}

void TestGlobeNetworkView::everyResultRowPropertyReachesThe3DView_data()
{
    QTest::addColumn<int>("category");
    QTest::addColumn<QString>("kindName");
    struct Row {
        const char *tag;
        SWMMModelLayer::Category category;
        const char *name;
    };
    const Row rows[] = {{"junctions", SWMMModelLayer::CatJunctions, "Junctions"},
                        {"outfalls", SWMMModelLayer::CatOutfalls, "Outfalls"},
                        {"storage", SWMMModelLayer::CatStorage, "Storage units"},
                        {"dividers", SWMMModelLayer::CatDividers, "Dividers"},
                        {"conduits", SWMMModelLayer::CatConduits, "Conduits"},
                        {"pumps", SWMMModelLayer::CatPumps, "Pumps"},
                        {"orifices", SWMMModelLayer::CatOrifices, "Orifices"},
                        {"weirs", SWMMModelLayer::CatWeirs, "Weirs"},
                        {"outlets", SWMMModelLayer::CatOutlets, "Outlets"},
                        {"subcatchments", SWMMModelLayer::CatSubcatchments, "Subcatchments"},
                        {"raingages", SWMMModelLayer::CatRainGages, "Rain gages"}};
    for (const Row &row : rows)
        QTest::newRow(row.tag) << int(row.category) << QString::fromLatin1(row.name);
}

void TestGlobeNetworkView::everyResultRowPropertyReachesThe3DView()
{
    // Phase E, results side (after C1, C2, C5): every Q_PROPERTY of a results row's style, and
    // its LabelConfig, changes something the 3D view shows (the network snapshot, the result
    // colors, the overlay's labels or the drape), or sits in allowedRowReason(). One row per
    // kind, on a run of the style matrix model; the matrix goes to
    // tests/output/globe3d/p6/styles/style-matrix-3d-results.txt.
    QFETCH(int, category);
    QFETCH(QString, kindName);
    const auto cat = static_cast<SWMMModelLayer::Category>(category);
    const bool firstRow = cat == SWMMModelLayer::CatJunctions;
    using OpenSWMM::Render::FeatureSublayer;
    using OpenSWMM::Render::FeatureSublayerStyle;

    const QString inp = writeStyleMatrixModel();
    QVERIFY2(!inp.isEmpty(), "the style matrix model was not written");
    const QString base = inp.left(inp.size() - 4);
    QCOMPARE(swmm_engine_run(inp.toUtf8().constData(),
                             (base + QStringLiteral(".rpt")).toUtf8().constData(),
                             (base + QStringLiteral(".out")).toUtf8().constData(), nullptr),
             0);
    Harness h;
    QVERIFY(h.open(inp));
    const QString dem =
        writeGround(QStringLiteral("ground_3857.tif"), [](double, double) { return kGround; });
    QVERIFY(!dem.isEmpty());
    QVERIFY2(h.loadTerrain(dem, 0.0, 45.0), "the DEM never reached the 3D view");
    SWMMModelLayer *model = h.window->modelLayer();
    SceneOverlayWidget *overlay = h.globe->sceneOverlay();
    QVERIFY(overlay);
    model->setShowLabels(false);
    auto *results = new SWMMResultsLayer(base + QStringLiteral(".out"), model, h.ws);
    QList<QString> warnings, errors;
    QVERIFY2(results->openResults(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    QVERIFY(results->totalTimeSteps() >= 2);
    h.canvas->addLayer(results, true);
    const int step = std::min(2, results->totalTimeSteps() - 1);
    results->setCurrentTimeStep(step);
    QTRY_VERIFY(h.globe->network() && h.globe->network()->elevated && h.globe->resultColors());
    FeatureSublayer *row = results->featureSublayer(cat);
    if (!row || !row->featureStyle())
        QSKIP("the results layer has no row for this kind");
    FeatureSublayerStyle *style = row->featureStyle();
    row->setVisible(true);

    struct Signature {
        quint64 network = 0;
        quint64 colors = 0;
        quint64 labels = 0;
        quint64 drape = 0;
    };
    const auto hashOfColors = [](const std::shared_ptr<const ResultColorsSnapshot> &colors) {
        quint64 hash = 1469598103934665603ull;
        if (!colors)
            return hash;
        for (quint32 color : colors->colors)
            hash = (hash ^ color) * 1099511628211ull;
        // C3: the geometry channels beside the colors.
        for (const std::vector<float> *channel :
             {&colors->sizes, &colors->shapes, &colors->widths, &colors->dashes})
            for (float value : *channel)
                hash = (hash ^ quint64(qRound(value * 16.0f) + 1024)) * 1099511628211ull;
        return hash;
    };
    const auto signature = [&]() -> Signature {
        h.loadDeepestTiles(); // the labels' visibility reads the cached height tiles
        const std::shared_ptr<const NetworkSnapshot> network = h.globe->network();
        return {network ? hashOf(*network) : 0, hashOfColors(h.globe->resultColors()),
                hashOfLabels(overlay), hashOfCatchments(*h.globe)};
    };
    // Every row change rebuilds the network (C2's connect) and a renderer swap recolors it: wait
    // for either.
    const auto rebuildAfter = [&](const std::function<void()> &edit) {
        const std::shared_ptr<const NetworkSnapshot> before = h.globe->network();
        const quint64 revision = before ? before->revision : 0;
        const std::shared_ptr<const ResultColorsSnapshot> colorsBefore = h.globe->resultColors();
        const quint64 colorsRevision = colorsBefore ? colorsBefore->revision : 0;
        edit();
        return QTest::qWaitFor(
            [&] {
                const std::shared_ptr<const NetworkSnapshot> now = h.globe->network();
                const std::shared_ptr<const ResultColorsSnapshot> colors = h.globe->resultColors();
                return (now && now->revision != revision) ||
                       (colors && colors->revision != colorsRevision);
            },
            3000);
    };
    const auto reachesOf = [](const Signature &changed, const Signature &baseline) {
        QStringList reaches;
        if (changed.network != baseline.network)
            reaches << QStringLiteral("network");
        if (changed.colors != baseline.colors)
            reaches << QStringLiteral("colors");
        if (changed.labels != baseline.labels)
            reaches << QStringLiteral("labels");
        if (changed.drape != baseline.drape)
            reaches << QStringLiteral("drape");
        return reaches.join(QLatin1Char('+'));
    };

    const QString matrixDir = QDir::cleanPath(
        QDir(QStringLiteral(SWMMVIS_GLOBE_TEST_OUTPUT)).filePath(QStringLiteral("../p6/styles")));
    QDir().mkpath(matrixDir);
    QFile matrix(matrixDir + QStringLiteral("/style-matrix-3d-results.txt"));
    QVERIFY(matrix.open(QIODevice::WriteOnly | QIODevice::Text |
                        (firstRow ? QIODevice::Truncate : QIODevice::Append)));
    QTextStream out(&matrix);
    if (firstRow)
        out << "3D view style matrix, results rows (everyResultRowPropertyReachesThe3DView, "
            << QDateTime::currentDateTime().toString(Qt::ISODate) << ")\n"
            << "row | property | reaches | from -> to | note\n"
            << "reaches: network = the network snapshot changed; colors = the result colors "
               "changed; labels = the overlay's labels changed; drape = the subcatchment drape "
               "changed; none = nothing changed (allowed: with the reason; UNEXPECTED otherwise)\n";
    out << "\n[" << kindName << "] " << row->id() << " (" << style->metaObject()->className()
        << ", step " << step << ")\n";

    // The model's symbol of a node kind: its ground marker gates the row's size and shape.
    const bool isNode = cat == SWMMModelLayer::CatJunctions || cat == SWMMModelLayer::CatOutfalls ||
                        cat == SWMMModelLayer::CatStorage || cat == SWMMModelLayer::CatDividers;
    const auto nodeSymbol = [&] {
        return cat == SWMMModelLayer::CatOutfalls   ? model->outfallSymbol()
               : cat == SWMMModelLayer::CatStorage  ? model->storageSymbol()
               : cat == SWMMModelLayer::CatDividers ? model->dividerSymbol()
                                                    : model->junctionSymbol();
    };
    const auto setNodeSymbol = [&](const SWMMElementSymbol &symbol) {
        if (cat == SWMMModelLayer::CatOutfalls)
            model->setOutfallSymbol(symbol);
        else if (cat == SWMMModelLayer::CatStorage)
            model->setStorageSymbol(symbol);
        else if (cat == SWMMModelLayer::CatDividers)
            model->setDividerSymbol(symbol);
        else
            model->setJunctionSymbol(symbol);
    };

    QStringList failures;
    int reaching = 0;
    int allowed = 0;
    Signature baseline = signature();
    const QMetaObject *meta = style->metaObject();
    for (int p = QObject::staticMetaObject.propertyCount(); p < meta->propertyCount(); ++p) {
        const QMetaProperty property = meta->property(p);
        if (!property.isWritable())
            continue;
        const QString name = QLatin1String(property.name());
        const QString reason = allowedRowReason(row->archetype(), cat, name);
        const QVariant original = property.read(style);
        QVariantList candidates = nudgesFor(property, original);
        if (name == QLatin1String("attribute")) {
            // Another result variable of the kind, when it has one.
            for (const auto &field : results->availableAttributes(cat))
                if (field.name != original.toString()) {
                    candidates.prepend(field.name);
                    break;
                }
        }
        // Enablers around the nudges: the conditions under which the property shows in 2D. A row
        // drawn as dots has no dash; a kind's renderer classifies over the row's own attribute,
        // color and ramp (displayedColors), in 2D too.
        QList<std::function<void()>> undo;
        QString enabled;
        OpenSWMM::Render::LineFeatureSublayerStyle *lineStyle = row->lineStyle();
        const bool stroke = name == QLatin1String("dashPattern") ||
                            name == QLatin1String("capStyle") ||
                            name == QLatin1String("customDash"); // PF9
        if (lineStyle && !lineStyle->renderAsLine() && stroke) {
            rebuildAfter([&] { lineStyle->setRenderAsLine(true); });
            undo.append([&] { lineStyle->setRenderAsLine(false); });
            enabled += QStringLiteral(" (drawn as a line: a dot has no dash)");
        }
        const bool ownColors = name == QLatin1String("attribute") ||
                               name == QLatin1String("color") ||
                               name == QLatin1String("useColorRamp");
        if (ownColors && results->kindRenderer(cat)) {
            QVERIFY2(results->kindRendererIsDefault(cat), "the fixture's kind renderer is default");
            rebuildAfter([&] { results->setKindRenderer(cat, nullptr); });
            undo.append([&] { results->resetKindRendererToDefaults(cat); });
            enabled += QStringLiteral(
                " (without the kind's renderer: its classes win over the row's colors, in 2D too)");
            if (name == QLatin1String("color") && style->useColorRamp()) {
                rebuildAfter([&] { style->setUseColorRamp(false); });
                undo.append([&] { style->setUseColorRamp(true); });
                enabled += QStringLiteral(" (ramp off)");
            }
        }
        // A ring where a node meets the ground keeps its ground style (R39; owner 2026-12-09): the
        // row's size and shape show on the Glyph ground marker, as the model matrix checks outlines.
        if (isNode && row->pointStyle() &&
            (name == QLatin1String("markerSizePx") || name == QLatin1String("shape"))) {
            const SWMMElementSymbol ground = nodeSymbol();
            SWMMElementSymbol glyph = ground;
            glyph.groundMarker = SWMMElementSymbol::GroundMarker::Glyph;
            rebuildAfter([&, glyph] { setNodeSymbol(glyph); });
            undo.append([&, ground] { setNodeSymbol(ground); });
            enabled += QStringLiteral(" (on the Glyph ground marker: the Ring keeps its own)");
        }
        if (!undo.isEmpty())
            baseline = signature();
        QString how;
        QString note;
        for (const QVariant &candidate : candidates) {
            const bool rebuilt = rebuildAfter([&] { QVERIFY(property.write(style, candidate)); });
            const QString reaches = reachesOf(signature(), baseline);
            rebuildAfter([&] { QVERIFY(property.write(style, original)); });
            baseline = signature();
            note = describe(original) + QStringLiteral(" -> ") + describe(candidate) +
                   (rebuilt ? QString() : QStringLiteral(" (no rebuild)"));
            if (!reaches.isEmpty()) {
                how = reaches;
                break;
            }
        }
        for (auto it = undo.crbegin(); it != undo.crend(); ++it) {
            rebuildAfter(*it);
            baseline = signature();
        }
        note += enabled;
        if (how.isEmpty()) {
            if (reason.isEmpty()) {
                how = QStringLiteral("none UNEXPECTED");
                failures << row->id() + QLatin1Char('.') + name;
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
    // The row's LabelConfig (not a Q_PROPERTY): C5 paints the row's labels in the overlay.
    {
        const OpenSWMM::Render::LabelConfig original = style->labelConfig();
        OpenSWMM::Render::LabelConfig labeled = original;
        labeled.enabled = !original.enabled;
        labeled.expression = QStringLiteral("{name}");
        rebuildAfter([&] { style->setLabelConfig(labeled); });
        const QString reaches = reachesOf(signature(), baseline);
        rebuildAfter([&] { style->setLabelConfig(original); });
        baseline = signature();
        QString how = reaches;
        if (how.isEmpty()) {
            how = QStringLiteral("none UNEXPECTED");
            failures << row->id() + QStringLiteral(".labelConfig");
        } else {
            ++reaching;
        }
        out << "  labelConfig | " << how << " | enabled " << original.enabled << " -> "
            << labeled.enabled << ", expression {name}\n";
    }
    // The row's size channel (a Point row's sizeChannel, a Line row's widthChannel; not
    // Q_PROPERTYs): C3 sizes glyphs and widens lines per step.
    if (row->archetype() != FeatureSublayer::Archetype::Polygon) {
        OpenSWMM::Render::PointFeatureSublayerStyle *pointRow = row->pointStyle();
        OpenSWMM::Render::LineFeatureSublayerStyle *lineRow = row->lineStyle();
        const auto setChannel = [&](const OpenSWMM::Render::SizeChannel &channel) {
            if (pointRow)
                pointRow->setSizeChannel(channel);
            else
                lineRow->setWidthChannel(channel);
        };
        const OpenSWMM::Render::SizeChannel original =
            pointRow ? pointRow->sizeChannel() : lineRow->widthChannel();
        OpenSWMM::Render::SizeChannel sized = original;
        sized.enabled = !original.enabled;
        sized.attribute = style->attribute();
        sized.rangeMode = OpenSWMM::Render::RangeMode::FixedUser;
        sized.userMin = 0.0;
        sized.userMax = 1.0;
        sized.minPx = 20.0;
        sized.maxPx = 40.0;
        rebuildAfter([&] { setChannel(sized); });
        const QString reaches = reachesOf(signature(), baseline);
        rebuildAfter([&] { setChannel(original); });
        baseline = signature();
        QString how = reaches;
        const QString reason =
            allowedRowReason(row->archetype(), cat, QStringLiteral("sizeChannel"));
        if (how.isEmpty()) {
            if (reason.isEmpty()) {
                how = QStringLiteral("none UNEXPECTED");
                failures << row->id() + QStringLiteral(".sizeChannel");
            } else {
                how = QStringLiteral("none allowed: ") + reason;
                ++allowed;
            }
        } else {
            ++reaching;
        }
        out << "  sizeChannel | " << how << " | enabled " << original.enabled << " -> "
            << sized.enabled << ", " << sized.attribute << " 0..1 -> 20..40 px\n";
    }
    out << "\n"
        << kindName << " row: " << reaching << " properties reach the 3D view, " << allowed
        << " allowed with a reason, " << failures.size() << " unexpected"
        << (failures.isEmpty() ? "" : ": ") << failures.join(", ") << "\n";
    out.flush();
    QVERIFY2(failures.isEmpty(),
             qPrintable(QStringLiteral("no 3D effect: %1 (see %2)")
                            .arg(failures.join(QStringLiteral(", ")), matrix.fileName())));
}

void TestGlobeNetworkView::groundMarkerEditsReachTheViewWithResults()
{
    // G1 (owner 2026-12-09: the ground marker's style was not applied after an edit in the
    // symbology dialog): with the results shown and the network at its inverts over a terrain,
    // J2's ground ring (R39) takes every edit of the Junctions ground marker made through the
    // dialog's adapter, and keeps its ground size under a Junctions results row that sizes the
    // glyph (20 px); the step's colors still reach J2 (its body and stem: the pass keeps the
    // ring's own, test_scene_network's groundRingsKeepTheirStyleUnderResults). The editor's group
    // says where a ring shows.
    const QString folder = outputDir() + QStringLiteral("/ground-results");
    QVERIFY(QDir().mkpath(folder));
    const QString inp = folder + QStringLiteral("/scene_network_surcharge.inp");
    QFile::remove(inp);
    QVERIFY(QFile::copy(fixture(QStringLiteral("scene_network_surcharge.inp")), inp));
    const QString out = folder + QStringLiteral("/scene_network_surcharge.out");
    QCOMPARE(swmm_engine_run(
                 inp.toUtf8().constData(),
                 (folder + QStringLiteral("/scene_network_surcharge.rpt")).toUtf8().constData(),
                 out.toUtf8().constData(), nullptr),
             0);

    Harness h;
    QVERIFY(h.open(inp));
    const QString dem =
        writeGround(QStringLiteral("ground_3857.tif"), [](double, double) { return kGround; });
    QVERIFY(!dem.isEmpty());
    QVERIFY2(h.loadTerrain(dem, 0.0, 45.0), "the DEM never reached the 3D view");
    QTRY_VERIFY(h.globe->network() && h.globe->network()->elevated);
    SWMMModelLayer *model = h.window->modelLayer();
    auto *results = new SWMMResultsLayer(out, model, h.ws);
    QList<QString> warnings, errors;
    QVERIFY2(results->openResults(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    h.canvas->addLayer(results, true);
    OpenSWMM::Render::FeatureSublayer *junctions =
        results->featureSublayer(SWMMModelLayer::CatJunctions);
    QVERIFY(junctions && junctions->pointStyle());
    junctions->setVisible(true);
    junctions->pointStyle()->setMarkerSizePx(20.0);
    SwmmElementSymbolAdapter *adapter =
        model->elementSymbolAdapter(QStringLiteral("model.junctions"));
    QVERIFY(adapter);
    adapter->setProperty("groundMarker", int(SWMMElementSymbol::GroundMarker::Ring));
    adapter->setProperty("showGroundMarker", true);
    adapter->setProperty("groundOpacity", 1.0);

    SWMMModelLayer::Category category = SWMMModelLayer::CatJunctions;
    int row = -1;
    QVERIFY(model->findObjectLocation(QStringLiteral("J2"), &category, &row));
    const int j2 = model->soaIndexAt(category, row);
    QVERIFY(j2 >= 0);
    // J2's markers in the shown network: on the ground (its ring) or facing the screen (a glyph).
    const auto markersOfJ2 = [&](bool ground) {
        std::vector<NetworkMarker> found;
        const std::shared_ptr<const NetworkSnapshot> network = h.globe->network();
        for (std::size_t c = 0; network && c < network->chunks.size(); ++c) {
            const NetworkChunk &chunk = network->chunks[c];
            for (std::size_t m = 0; m < chunk.markers.size(); ++m) {
                const NetworkFeature &feature = network->features[chunk.markerFeatures[m]];
                if (feature.kind == NetworkFeature::Node && feature.index == j2 &&
                    (chunk.markers[m].ground > 0.5f) == ground)
                    found.push_back(chunk.markers[m]);
            }
        }
        return found;
    };
    const auto describe = [&](const char *edit) -> QString {
        const std::vector<NetworkMarker> rings = markersOfJ2(true);
        const std::vector<NetworkMarker> glyphs = markersOfJ2(false);
        QString state = QStringLiteral("%1: %2 ring(s), %3 glyph(s)")
                            .arg(QLatin1String(edit))
                            .arg(rings.size())
                            .arg(glyphs.size());
        if (!rings.empty())
            state += QStringLiteral("; ring size %1, fill %2, outline %3, outline width %4")
                         .arg(rings.front().size)
                         .arg(rings.front().fill, 8, 16, QLatin1Char('0'))
                         .arg(rings.front().outline, 8, 16, QLatin1Char('0'))
                         .arg(rings.front().outlineWidth);
        if (!glyphs.empty())
            state += QStringLiteral("; glyph size %1").arg(glyphs.front().size);
        return state;
    };
    // Whether J2 has one ring and no glyph, the ring as \p holds wants.
    const auto ringIs = [&](const std::function<bool(const NetworkMarker &)> &holds) {
        const std::vector<NetworkMarker> rings = markersOfJ2(true);
        return rings.size() == 1 && markersOfJ2(false).empty() && holds(rings.front());
    };

    // Each ground property, written as the dialog writes it, reaches the ring; the row's 20 px
    // never does.
    const QColor fill(200, 40, 40);
    const QColor outline(20, 160, 60);
    QColor halfFill = fill;
    halfFill.setAlpha(128); // round(255 x 0.5)
    struct Edit {
        const char *name;
        QVariant value;
        std::function<bool(const NetworkMarker &)> holds;
    };
    const QList<Edit> edits = {
        {"groundSize", 26.0, [](const NetworkMarker &r) { return r.size == 26.0f; }},
        {"groundFillColor", fill, [&](const NetworkMarker &r) { return r.fill == pack(fill); }},
        {"groundOutlineColor", outline,
         [&](const NetworkMarker &r) { return r.outline == pack(outline); }},
        {"groundOutlineWidth", 3.5, [](const NetworkMarker &r) { return r.outlineWidth == 3.5f; }},
        {"groundOpacity", 0.5,
         [&](const NetworkMarker &r) { return r.fill == pack(halfFill) && r.size == 26.0f; }},
    };
    for (const Edit &edit : edits) {
        QVERIFY(adapter->setProperty(edit.name, edit.value));
        QVERIFY2(QTest::qWaitFor([&] { return ringIs(edit.holds); }, 3000),
                 qPrintable(describe(edit.name)));
    }

    // The step's colors reach J2 under the ring's own.
    const auto j2Feature = [&]() -> std::optional<std::size_t> {
        const std::shared_ptr<const NetworkSnapshot> network = h.globe->network();
        for (std::size_t f = 0; network && f < network->features.size(); ++f)
            if (network->features[f].kind == NetworkFeature::Node &&
                network->features[f].index == j2)
                return f;
        return std::nullopt;
    };
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     const auto colors = h.globe->resultColors();
                     const auto network = h.globe->network();
                     const std::optional<std::size_t> f = j2Feature();
                     return colors && network && f &&
                            colors->networkRevision == network->revision &&
                            *f < colors->colors.size() && colors->colors[*f] != 0u;
                 },
                 5000),
             "the step's colors never reached J2");

    // Hidden, then back; the Glyph marker takes the row's size; the Ring again its own.
    QVERIFY(adapter->setProperty("showGroundMarker", false));
    QVERIFY2(QTest::qWaitFor(
                 [&] { return markersOfJ2(true).empty() && markersOfJ2(false).empty(); }, 3000),
             qPrintable(describe("showGroundMarker off")));
    QVERIFY(adapter->setProperty("showGroundMarker", true));
    QVERIFY2(QTest::qWaitFor([&] { return ringIs(edits.front().holds); }, 3000),
             qPrintable(describe("showGroundMarker on")));
    QVERIFY(adapter->setProperty("groundMarker", int(SWMMElementSymbol::GroundMarker::Glyph)));
    QVERIFY2(QTest::qWaitFor(
                 [&] {
                     const std::vector<NetworkMarker> glyphs = markersOfJ2(false);
                     return markersOfJ2(true).empty() && glyphs.size() == 1 &&
                            glyphs.front().size == 20.0f;
                 },
                 3000),
             qPrintable(describe("groundMarker Glyph")));
    QVERIFY(adapter->setProperty("groundMarker", int(SWMMElementSymbol::GroundMarker::Ring)));
    QVERIFY2(QTest::qWaitFor([&] { return ringIs(edits.front().holds); }, 3000),
             qPrintable(describe("groundMarker Ring")));

    openswmmvis::ui::SwmmElementSymbolEditor editor(adapter);
    auto *group = editor.findChild<QGroupBox *>(QStringLiteral("groundMarkerGroup"));
    QVERIFY(group);
    QVERIFY2(group->toolTip().contains(QStringLiteral("at invert elevations")) &&
                 group->toolTip().contains(QStringLiteral("over results")),
             qPrintable(group->toolTip()));
}

void TestGlobeNetworkView::resultRowStrokesMatch2D()
{
    // PF9 (owner 2026-12-09: the results line rows get a cap choice and a custom pattern, "drawn
    // the same in 2D and 3D"): the Conduits row's stroke as the 2D results layer pens C2 (when it
    // builds its items and when a step restyles them) and as the 3D network carries it. By default
    // round caps (2D's look from before): 3D dashes with round ends too. A custom stroke without a
    // list is solid in both; with {3, 1, 1, 1} and square caps 2D pens Qt's custom pattern and 3D
    // carries code 6, the list (zeros after), its period (6 widths of 6 px) and the square cap.
    const QString folder = outputDir() + QStringLiteral("/row-strokes");
    QVERIFY(QDir().mkpath(folder));
    const QString inp = folder + QStringLiteral("/scene_network.inp");
    QFile::remove(inp);
    QVERIFY(QFile::copy(fixture(QStringLiteral("scene_network.inp")), inp));
    const QString out = folder + QStringLiteral("/scene_network.out");
    QCOMPARE(swmm_engine_run(inp.toUtf8().constData(),
                             (folder + QStringLiteral("/scene_network.rpt")).toUtf8().constData(),
                             out.toUtf8().constData(), nullptr),
             0);
    Harness h;
    QVERIFY(h.open());
    SWMMModelLayer *model = h.window->modelLayer();
    auto *results = new SWMMResultsLayer(out, model, h.ws);
    QList<QString> warnings, errors;
    QVERIFY2(results->openResults(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    QVERIFY(results->totalTimeSteps() >= 2);
    h.canvas->addLayer(results, true);
    OpenSWMM::Render::FeatureSublayer *conduits =
        results->featureSublayer(SWMMModelLayer::CatConduits);
    QVERIFY(conduits && conduits->lineStyle());
    OpenSWMM::Render::LineFeatureSublayerStyle *lines = conduits->lineStyle();
    conduits->setVisible(true);
    QVERIFY(lines->renderAsLine());
    SWMMModelLayer::Category category = SWMMModelLayer::CatConduits;
    int c2Row = -1;
    QVERIFY(model->findObjectLocation(QStringLiteral("C2"), &category, &c2Row));
    const int c2 = model->soaIndexAt(category, c2Row);

    const auto c2Segments = [&] {
        std::vector<NetworkSegment> found;
        const std::shared_ptr<const NetworkSnapshot> network = h.globe->network();
        if (!network)
            return found;
        for (const NetworkChunk &chunk : network->chunks)
            for (std::size_t i = 0; i < chunk.segments.size(); ++i) {
                const NetworkFeature &feature = network->features[chunk.segmentFeatures[i]];
                if (feature.kind == NetworkFeature::Link && feature.index == c2)
                    found.push_back(chunk.segments[i]);
            }
        return found;
    };
    const auto rebuildAfter = [&](const std::function<void()> &edit) {
        const std::shared_ptr<const NetworkSnapshot> before = h.globe->network();
        const quint64 revision = before ? before->revision : 0;
        edit();
        return QTest::qWaitFor(
            [&] {
                const std::shared_ptr<const NetworkSnapshot> now = h.globe->network();
                return now && now->revision != revision;
            },
            3000);
    };
    // C2's 2D pen when the layer builds its items, and after a step restyles them.
    const auto pensOf2D = [&](int step) {
        std::pair<QPen, QPen> pens;
        results->setCurrentTimeStep(0);
        QGraphicsScene scene;
        results->populateScene(&scene, MapExtent(), nullptr);
        if (auto *item = qgraphicsitem_cast<QGraphicsPathItem *>(
                results->m_itemByFeature[int(SWMMModelLayer::CatConduits)].value(c2Row)))
            pens.first = item->pen();
        results->setCurrentTimeStep(step);
        results->restyleScene(&scene);
        if (auto *item = qgraphicsitem_cast<QGraphicsPathItem *>(
                results->m_itemByFeature[int(SWMMModelLayer::CatConduits)].value(c2Row)))
            pens.second = item->pen();
        results->depopulateScene(&scene);
        return pens;
    };
    QTRY_VERIFY(!c2Segments().empty());
    const int step = std::min(3, results->totalTimeSteps() - 1);

    // The defaults: round caps in both.
    QCOMPARE(lines->capStyle(), Qt::RoundCap);
    QVERIFY(rebuildAfter([&] {
        lines->setLineWidthPx(3.0);
        lines->setDashPattern(Qt::DashLine);
    }));
    for (const NetworkSegment &segment : c2Segments()) {
        QCOMPARE(segment.pattern, 2.0f);
        QCOMPARE(segment.dashCap, 2.0f);
    }
    {
        const auto [built, restyled] = pensOf2D(step);
        QCOMPARE(built.style(), Qt::DashLine);
        QCOMPARE(built.capStyle(), Qt::RoundCap);
        QCOMPARE(restyled.style(), Qt::DashLine);
        QCOMPARE(restyled.capStyle(), Qt::RoundCap);
    }

    // A custom stroke without a list: solid in both.
    QVERIFY(rebuildAfter([&] { lines->setDashPattern(Qt::CustomDashLine); }));
    for (const NetworkSegment &segment : c2Segments())
        QCOMPARE(segment.pattern, 1.0f);
    {
        const auto [built, restyled] = pensOf2D(step);
        QCOMPARE(built.style(), Qt::SolidLine);
        QCOMPARE(restyled.style(), Qt::SolidLine);
    }

    // {3, 1, 1, 1} with square caps.
    QVERIFY(rebuildAfter([&] {
        lines->setCustomDash({3.0, 1.0, 1.0, 1.0});
        lines->setCapStyle(Qt::SquareCap);
    }));
    const float expected[8] = {3.0f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f};
    QVERIFY(!c2Segments().empty());
    for (const NetworkSegment &segment : c2Segments()) {
        QCOMPARE(segment.width, 6.0f);
        QCOMPARE(segment.pattern, 6.0f);
        QCOMPARE(segment.dash, 36.0f);
        QCOMPARE(segment.dashCap, 1.0f);
        QVERIFY(std::equal(segment.custom, segment.custom + 8, expected));
    }
    {
        const auto [built, restyled] = pensOf2D(step);
        for (const QPen &pen : {built, restyled}) {
            QCOMPARE(pen.style(), Qt::CustomDashLine);
            QCOMPARE(pen.dashPattern(), (QList<qreal>{3.0, 1.0, 1.0, 1.0}));
            QCOMPARE(pen.capStyle(), Qt::SquareCap);
        }
    }
    // Flat caps.
    QVERIFY(rebuildAfter([&] { lines->setCapStyle(Qt::FlatCap); }));
    for (const NetworkSegment &segment : c2Segments())
        QCOMPARE(segment.dashCap, 0.0f);
    {
        const auto [built, restyled] = pensOf2D(step);
        QCOMPARE(built.capStyle(), Qt::FlatCap);
        QCOMPARE(restyled.capStyle(), Qt::FlatCap);
    }
}

void TestGlobeNetworkView::lineRowEditorEditsTheStroke()
{
    // PF9 (owner 2026-12-09): a results line row's editor (its "Base symbol & labels" under a
    // classified renderer) offers a Custom stroke whose Dash pattern field takes 1 to 4 dash and
    // gap pairs in line widths and refuses another list, and Caps (flat, square, round) for every
    // stroke; both live both ways with the row's style.
    OpenSWMM::Render::FeatureSublayer row(
        OpenSWMMVis::CatConduits, QStringLiteral("results.conduits"), QStringLiteral("Conduits"));
    OpenSWMM::Render::LineFeatureSublayerStyle *style = row.lineStyle();
    QVERIFY(style);
    openswmmvis::ui::LineFeatureStyleEditor editor(style);
    auto *stroke = editor.findChild<openswmmvis::ui::DashStyleCombo *>();
    auto *pattern = editor.findChild<QLineEdit *>(QStringLiteral("lineDashPattern"));
    auto *caps = editor.findChild<QComboBox *>(QStringLiteral("lineCapStyle"));
    QVERIFY2(stroke && pattern && caps, "no stroke style, dash pattern or caps");
    QVERIFY(stroke->findData(int(Qt::CustomDashLine)) >= 0);
    QCOMPARE(pattern->placeholderText(), QStringLiteral("4 2 1 2"));
    QCOMPARE(caps->count(), 3);
    QCOMPARE(caps->itemData(0).toInt(), int(Qt::FlatCap));
    QCOMPARE(caps->itemData(1).toInt(), int(Qt::SquareCap));
    QCOMPARE(caps->itemData(2).toInt(), int(Qt::RoundCap));
    QCOMPARE(caps->currentData().toInt(), int(Qt::RoundCap));
    QVERIFY(caps->isEnabled() && !pattern->isEnabled() && pattern->text().isEmpty());

    // Edits reach the style; a list that is not 1 to 4 pairs is refused.
    stroke->setPenStyle(Qt::CustomDashLine);
    QCOMPARE(style->dashPattern(), Qt::CustomDashLine);
    QVERIFY(pattern->isEnabled());
    pattern->setText(QStringLiteral("4 2 1 2"));
    emit pattern->editingFinished();
    QCOMPARE(style->customDash(), (QList<qreal>{4.0, 2.0, 1.0, 2.0}));
    pattern->setText(QStringLiteral("4 2 0 2"));
    emit pattern->editingFinished();
    QCOMPARE(style->customDash(), (QList<qreal>{4.0, 2.0, 1.0, 2.0}));
    QCOMPARE(pattern->text(), QStringLiteral("4 2 1 2"));
    QVERIFY2(pattern->toolTip().contains(QStringLiteral("refused")),
             qPrintable(pattern->toolTip()));
    caps->setCurrentIndex(caps->findData(int(Qt::SquareCap)));
    QCOMPARE(style->capStyle(), Qt::SquareCap);

    // The style's changes reach the editor.
    style->setCustomDash({1.0, 1.0});
    QCOMPARE(pattern->text(), QStringLiteral("1 1"));
    style->setCapStyle(Qt::FlatCap);
    QCOMPARE(caps->currentData().toInt(), int(Qt::FlatCap));
    style->setDashPattern(Qt::DotLine);
    QCOMPARE(stroke->penStyle(), Qt::DotLine);
    QVERIFY(!pattern->isEnabled() && caps->isEnabled());
}

void TestGlobeNetworkView::zoomCommandsFrameTheView()
{
    // Owner 2026-12-09 ("The zoom to extent is also not working"): the canvas's zoom commands, as
    // the layer tree's Zoom to Layer (MapCanvas::zoomToExtent), Zoom to Selection and Zoom to Full
    // Extent call them, frame the 3D view while it is shown, as they frame the 2D map: the
    // camera comes back from 50 km away to look at what was asked for.
    Harness h;
    QVERIFY(h.open());
    SWMMModelLayer *model = h.window->modelLayer();
    const GeoFrame &frame = *h.globe->frame();
    SceneCameraModel *camera = h.globe->camera();
    SceneNavigationController *navigation = h.globe->navigation();
    // Away as the user takes the view (GlobeView::setExtent, as navigating does): from then on
    // the view no longer follows the hidden map's extent, so only the commands bring it back.
    const auto goAway = [&] {
        navigation->stopAnimation();
        camera->setMode(SceneCameraModel::Mode::Plan);
        h.globe->setExtent(
            MapExtent(kC2X + 49800.0, kC2Y + 49800.0, kC2X + 50200.0, kC2Y + 50200.0));
        double x = 0.0;
        double y = 0.0;
        double height = 0.0;
        QVERIFY(frame.worldToCanvas(camera->target(), x, y, height));
        QVERIFY(std::abs(x - (kC2X + 50000.0)) < 50.0);
    };
    // Where the camera looks once it has settled, in canvas coordinates.
    const auto lookingAt = [&](QPointF &at) {
        if (!QTest::qWaitFor([&] { return !navigation->isAnimating(); }, 5000))
            return false;
        double x = 0.0;
        double y = 0.0;
        double height = 0.0;
        if (!frame.worldToCanvas(camera->target(), x, y, height))
            return false;
        at = QPointF(x, y);
        return true;
    };
    const MapExtent layerExtent = h.canvas->layerExtentInCanvasCRS(model);
    QVERIFY(layerExtent.isValid());
    const QPointF layerCenter(layerExtent.centerX(), layerExtent.centerY());

    // Zoom to Layer.
    goAway();
    QVERIFY(h.canvas->zoomToExtent(layerExtent));
    QPointF at;
    QVERIFY(lookingAt(at));
    QVERIFY2(QLineF(at, layerCenter).length() < 5.0,
             qPrintable(QStringLiteral("Zoom to Layer: the view looks %1 from the layer's center")
                            .arg(QLineF(at, layerCenter).length())));
    QVERIFY2(camera->range() < 5000.0, qPrintable(QString::number(camera->range())));

    // Zoom to Selection: J2.
    goAway();
    model->setSelectedElementNames({QStringLiteral("J2")});
    QVERIFY(h.canvas->zoomToSelection());
    QVERIFY(lookingAt(at));
    QVERIFY2(QLineF(at, QPointF(kJ2X, kC2Y)).length() < 5.0,
             qPrintable(QStringLiteral("Zoom to Selection: the view looks %1 from J2")
                            .arg(QLineF(at, QPointF(kJ2X, kC2Y)).length())));

    // Zoom to Full Extent (the canvas's own, as file loads call it).
    goAway();
    h.canvas->zoomToFullExtent();
    QVERIFY(lookingAt(at));
    const MapExtent full = h.canvas->fullExtent();
    QVERIFY2(QLineF(at, QPointF(full.centerX(), full.centerY())).length() < 5.0,
             qPrintable(QStringLiteral("Zoom to Full Extent: the view looks %1 from its center")
                            .arg(QLineF(at, QPointF(full.centerX(), full.centerY())).length())));
}

void TestGlobeNetworkView::theProfileZoomsTheView()
{
    // Owner 2026-12-25: a node or link zoomed to from the 1D profile, by its double click or its
    // menu's "Zoom to on map", moved only the 2D map under the 3D view, and a node not even that.
    Harness h;
    QVERIFY(h.open());
    SWMMModelLayer *model = h.window->modelLayer();
    ProfileRouter::Path path;
    QString error;
    QVERIFY2(openswmmvis::project::profilePath(model->engine(), {QStringLiteral("C2")}, &path.nodes,
                                               &path.linkIds, &error),
             qPrintable(error));
    QCOMPARE(path.nodes.size(), 2);
    ProfilePlotDialog dialog(model, nullptr, path, h.window);
    auto *plot = dialog.findChild<ProfilePlotWidget *>();
    QVERIFY(plot);

    const GeoFrame &frame = *h.globe->frame();
    SceneCameraModel *camera = h.globe->camera();
    SceneNavigationController *navigation = h.globe->navigation();
    // Away as the user takes the view: from then on it does not follow the hidden map's extent.
    const auto goAway = [&] {
        navigation->stopAnimation();
        camera->setMode(SceneCameraModel::Mode::Plan);
        h.globe->setExtent(
            MapExtent(kC2X + 49800.0, kC2Y + 49800.0, kC2X + 50200.0, kC2Y + 50200.0));
    };
    // How far from (x, kC2Y) the camera looks once it has settled, in canvas units.
    const auto missed = [&](double x) {
        double atX = 0.0;
        double atY = 0.0;
        double height = 0.0;
        if (!QTest::qWaitFor([&] { return !navigation->isAnimating(); }, 5000) ||
            !frame.worldToCanvas(camera->target(), atX, atY, height))
            return 1e9;
        return std::hypot(atX - x, atY - kC2Y);
    };

    goAway();
    QVERIFY(missed(kC2X) > 50000.0);
    emit plot->linkDoubleClicked(0);
    QVERIFY2(missed(kC2X) < 5.0, qPrintable(QStringLiteral("C2: %1 off").arg(missed(kC2X))));
    QVERIFY2(camera->range() < 5000.0, qPrintable(QString::number(camera->range())));

    goAway();
    emit plot->nodeDoubleClicked(0);
    QVERIFY2(missed(kJ2X) < 5.0, qPrintable(QStringLiteral("J2: %1 off").arg(missed(kJ2X))));
    QVERIFY2(camera->range() < 5000.0, qPrintable(QString::number(camera->range())));

    // The menu selects the node too.
    goAway();
    QTimer poll;
    poll.setInterval(20);
    QObject::connect(&poll, &QTimer::timeout, [&] {
        auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        if (!menu)
            return;
        poll.stop();
        for (QAction *action : menu->actions())
            if (action->text() == QStringLiteral("Zoom to on map")) {
                menu->setActiveAction(action);
                QTest::keyClick(menu, Qt::Key_Return);
                return;
            }
        menu->close();
    });
    poll.start();
    emit plot->nodeRightClicked(1, h.window->mapToGlobal(QPoint(50, 50)));
    QVERIFY(!poll.isActive());
    QVERIFY2(missed(kO1X) < 5.0, qPrintable(QStringLiteral("O1: %1 off").arg(missed(kO1X))));
    QCOMPARE(model->selectedElementNames(), QStringList{QStringLiteral("O1")});

    // In 2D as well.
    h.window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Canvas2D);
    h.canvas->zoomToFullExtent();
    emit plot->nodeDoubleClicked(0);
    const MapExtent framed = h.canvas->extent();
    QVERIFY2(std::hypot(framed.centerX() - kJ2X, framed.centerY() - kC2Y) < 5.0,
             qPrintable(QStringLiteral("2D: %1, %2").arg(framed.centerX()).arg(framed.centerY())));
}

void TestGlobeNetworkView::zoomToAnObjectMovesIn_data()
{
    QTest::addColumn<double>("ground");
    QTest::newRow("low ground") << kGround;
    QTest::newRow("high ground") << 1600.0;
}

void TestGlobeNetworkView::zoomToAnObjectMovesIn()
{
    // Owner 2026-12-25 ("zoom to extent feature does not really appear to zoom in but only center
    // it in 3d"): a zoom command brings the object up to fill the view, in every mode, wherever
    // its ground is: here 100 m over the model's lowest (the base height).
    QFETCH(double, ground);
    Harness h;
    QVERIFY(h.open());
    const QString dem =
        writeGround(QStringLiteral("zoom_plateau_%1.tif").arg(ground),
                    [&](double, double y) { return y < 7429900.0 ? ground - 100.0 : ground; });
    QVERIFY(!dem.isEmpty());
    QVERIFY(h.loadTerrain(dem, 0.0, 0.0, ground));
    QVERIFY(std::abs(h.window->terrainDisplay()->baseHeight() - (ground - 100.0)) < 1.0);

    using Mode = SceneCameraModel::Mode;
    SWMMModelLayer *model = h.window->modelLayer();
    const GeoFrame &frame = *h.globe->frame();
    SceneCameraModel *camera = h.globe->camera();
    SceneNavigationController *navigation = h.globe->navigation();
    // Where the ground at a canvas position is in the view, as fractions of it.
    const auto seenAt = [&](double x) {
        Vec3d world;
        std::optional<QPointF> p;
        if (frame.canvasToWorld(x, kC2Y, ground, world))
            p = camera->pixelAt(world);
        return p ? QPointF(p->x() / h.globe->width(), p->y() / h.globe->height())
                 : QPointF(-9.0, -9.0);
    };
    // How far inside the view's nearest edge that is.
    const auto inside = [](const QPointF &p) {
        return std::min({p.x(), 1.0 - p.x(), p.y(), 1.0 - p.y()});
    };
    // Away, as the user takes the view: 250 m off, and 60 m past C2's middle.
    const auto goAway = [&](Mode mode, double heading, double tilt) {
        navigation->stopAnimation();
        h.globe->setExtent(h.canvas->layerExtentInCanvasCRS(model));
        camera->setMode(mode);
        Vec3d aim;
        QVERIFY(frame.canvasToWorld(kC2X + 100.0, kC2Y, ground, aim));
        camera->lookAt(aim, 250.0, heading, tilt);
    };
    const auto settled = [&] {
        return QTest::qWaitFor([&] { return !navigation->isAnimating(); }, 5000);
    };
    // J2 in the middle of the view, 10 m of ground above and below it, and the ground met there.
    const auto checkNode = [&](const QString &how) {
        QVERIFY(settled());
        const QPointF at = seenAt(kJ2X);
        Vec3d world;
        QVERIFY(frame.canvasToWorld(kJ2X, kC2Y, ground, world));
        const CameraView view = camera->view();
        const double half = view.orthographic
                                ? view.halfHeight
                                : (world - view.eye).length() *
                                      std::tan(0.5 * SceneCameraModel::kFieldOfView * M_PI / 180.0);
        const std::optional<Vec3d> met =
            camera->worldAt(QPointF(0.5 * h.globe->width(), 0.5 * h.globe->height()));
        const double off = met ? (*met - world).length() : 1e9;
        QVERIFY2(QLineF(at, QPointF(0.5, 0.5)).length() < 0.02 && std::abs(half - 10.0) < 0.5 &&
                     off < 2.0,
                 qPrintable(QStringLiteral("%1: J2 at %2, %3 of the view, which shows %4 m to its "
                                           "edge and meets the ground %5 m off")
                                .arg(how)
                                .arg(at.x())
                                .arg(at.y())
                                .arg(half)
                                .arg(off)));
    };
    struct View {
        const char *name;
        Mode mode;
        double heading;
        double tilt;
    };
    const View views[] = {{"plan", Mode::Plan, 0.0, 0.0},
                          {"straight down", Mode::Perspective, 0.0, 0.0},
                          {"straight down, turned", Mode::Perspective, 90.0, 0.0},
                          {"tilted", Mode::Perspective, 0.0, 66.0},
                          {"along C2", Mode::Perspective, 90.0, 66.0},
                          {"across the axes", Mode::Perspective, 135.0, 45.0},
                          {"orthographic", Mode::Ortho, 30.0, 50.0}};
    for (const View &v : views) {
        const QString how = QString::fromLatin1(v.name);
        // The link: both ends in the view, the nearer one close to its edge.
        goAway(v.mode, v.heading, v.tilt);
        model->setSelectedElementNames({QStringLiteral("C2")});
        QVERIFY(h.canvas->zoomToSelection());
        QVERIFY(settled());
        const double edge = std::min(inside(seenAt(kJ2X)), inside(seenAt(kO1X)));
        QVERIFY2(
            edge > 0.03 && edge < 0.2,
            qPrintable(
                QStringLiteral("%1: C2 ends %2 of the view from its edge").arg(how).arg(edge)));

        goAway(v.mode, v.heading, v.tilt);
        model->setSelectedElementNames({QStringLiteral("J2")});
        QVERIFY(h.canvas->zoomToSelection());
        checkNode(how + QStringLiteral(", Zoom to Selection"));
    }

    // The ribbon's Zoom Extent and the marker's flight to the model, from above: what they frame
    // reaches the view's edges on high ground too.
    const auto edgeOf = [&](const MapExtent &e) {
        double least = 1.0;
        for (const QPointF &corner : {QPointF(e.xMin(), e.yMin()), QPointF(e.xMin(), e.yMax()),
                                      QPointF(e.xMax(), e.yMin()), QPointF(e.xMax(), e.yMax())}) {
            Vec3d world;
            std::optional<QPointF> p;
            if (frame.canvasToWorld(corner.x(), corner.y(), ground, world))
                p = camera->pixelAt(world);
            least =
                p ? std::min(least, inside({p->x() / h.globe->width(), p->y() / h.globe->height()}))
                  : -9.0;
        }
        return least;
    };
    goAway(Mode::Plan, 0.0, 0.0);
    h.window->zoomToFullExtent();
    const double full = edgeOf(h.canvas->fullExtent());
    QVERIFY2(full > 0.0 && full < 0.1, qPrintable(QStringLiteral("Zoom Extent: %1").arg(full)));
    goAway(Mode::Plan, 0.0, 0.0);
    h.globe->flyToModel();
    QVERIFY(settled());
    const double flown = edgeOf(h.canvas->layerExtentInCanvasCRS(model));
    QVERIFY2(flown > 0.0 && flown < 0.12, qPrintable(QStringLiteral("model: %1").arg(flown)));

    // The panels' own zooms: the attribute table's to the selection, the object browser's on a
    // double click.
    AttributeTablePanel table;
    table.setProject(model, h.window->selectionManager(), h.globe);
    table.showModelCategory(model, SWMMModelLayer::CatJunctions);
    h.window->selectionManager()->select(SWMMObjectRef(SWMMObjectRef::Node, QStringLiteral("J2")));
    goAway(Mode::Perspective, 0.0, 45.0);
    QVERIFY(QMetaObject::invokeMethod(&table, "onZoomToSelectedClicked", Qt::DirectConnection));
    checkNode(QStringLiteral("attribute table"));

    ObjectBrowserPanel browser;
    browser.setProject(model, h.window->selectionManager(), h.globe);
    auto *tree = browser.findChild<QTreeView *>();
    QVERIFY(tree);
    const QModelIndexList found =
        tree->model()->match(tree->model()->index(0, 0), Qt::DisplayRole, QStringLiteral("J2"), 1,
                             Qt::MatchExactly | Qt::MatchRecursive);
    QCOMPARE(found.size(), 1);
    goAway(Mode::Perspective, 0.0, 45.0);
    emit tree->doubleClicked(found.first());
    checkNode(QStringLiteral("object browser"));
}

void TestGlobeNetworkView::aRightClickOpensTheObjectMenu()
{
    // Owner 2026-12-09 ("the right clicking context menu options of object including plotting
    // options available in the legacy 2D view are not available"): in 3D a right drag orbits, a
    // right click without a drag opens the Select tool's object menu, as in 2D, for the object the
    // view drew under the pointer (R29): on the buried pipe C2 2 m from J2's body its Zoom to
    // Object frames C2, not the node within the 2D tolerance.
    Harness h;
    QVERIFY(h.open());
    const QString dem =
        writeGround(QStringLiteral("ground_3857.tif"), [](double, double) { return kGround; });
    QVERIFY(!dem.isEmpty());
    QVERIFY2(h.loadTerrain(dem, 0.0, 45.0), "the DEM never reached the 3D view");
    QTRY_VERIFY(h.globe->network() && h.globe->network()->elevated);
    h.window->activateSelectTool();
    // A pick tolerance (Preferences) that takes J2 into the 2D map search around the pipe's
    // point: the menu must still name what the view drew under the pointer.
    auto *select = h.tool<OpenSWMMVisMapToolSelect>();
    QVERIFY(select);
    select->setPixelTolerance(20);
    const GeoFrame &frame = *h.globe->frame();
    SceneCameraModel *camera = h.globe->camera();
    SceneNavigationController *navigation = h.globe->navigation();
    // Aimed 60 m east of C2's middle, so only a Zoom to Object on C2 brings the view back to it
    // (one on J2 frames a point, which moves nothing).
    Vec3d aim;
    QVERIFY(frame.canvasToWorld(kC2X + 60.0, kC2Y, kGround, aim));
    camera->lookAt(aim, 400.0, 0.0, 45.0);
    const CameraView view = camera->view();
    Vec3d world;
    constexpr double kBesideJ2 = 2.0;
    QVERIFY(
        frame.canvasToWorld(kJ2X + kBesideJ2, kC2Y, 9.0 - kBesideJ2 / (kO1X - kJ2X) + 0.5, world));
    const std::optional<QPointF> p = view.pixelAt(world);
    QVERIFY(p && h.globe->rect().contains(p->toPoint()));
    const QPoint onPipe(int(std::lround(p->x())), int(std::lround(p->y())));

    // Choose Zoom to Object in the menu the click opens.
    QStringList offered;
    bool chose = false;
    QTimer poll;
    poll.setInterval(20);
    QObject::connect(&poll, &QTimer::timeout, [&] {
        auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        if (!menu)
            return;
        poll.stop();
        for (QAction *action : menu->actions())
            offered << action->text();
        for (QAction *action : menu->actions())
            if (action->text() == QObject::tr("Zoom to Object")) {
                menu->setActiveAction(action);
                QTest::keyClick(menu, Qt::Key_Return);
                chose = true;
                return;
            }
        menu->close();
    });
    poll.start();
    const QPoint inCanvas = h.globe->mapTo(h.canvas, onPipe);
    QWidget *under = h.canvas->childAt(inCanvas);
    QWidget *target = under ? under : h.globe;
    const QPoint local = target->mapFrom(h.canvas, inCanvas);
    QTest::mousePress(target, Qt::RightButton, Qt::NoModifier, local);
    QTest::mouseRelease(target, Qt::RightButton, Qt::NoModifier, local);
    QTRY_VERIFY2_WITH_TIMEOUT(!poll.isActive(), "no menu opened on the right click", 3000);
    QVERIFY2(chose, qPrintable(QStringLiteral("the menu offered %1").arg(offered.join(", "))));
    QVERIFY2(offered.contains(QObject::tr("Plot Time Series…")),
             qPrintable(QStringLiteral("the menu offered %1").arg(offered.join(", "))));
    QVERIFY(QTest::qWaitFor([&] { return !navigation->isAnimating(); }, 5000));
    double x = 0.0;
    double y = 0.0;
    double height = 0.0;
    QVERIFY(frame.worldToCanvas(camera->target(), x, y, height));
    // Along the pipe the view looks at C2's middle (J2 is 100 m west); across it the tilted
    // camera's target is wherever its ray meets the 30 m ground.
    QVERIFY2(std::abs(x - kC2X) < 5.0,
             qPrintable(QStringLiteral("Zoom to Object looks at x %1: %2 from C2's middle, %3 from "
                                       "J2")
                            .arg(x, 0, 'f', 1)
                            .arg(x - kC2X, 0, 'f', 1)
                            .arg(x - kJ2X, 0, 'f', 1)));
    // Up close (owner 2026-12-25): C2's ends stand a tenth of its length inside the edges.
    Vec3d end;
    QVERIFY(frame.canvasToWorld(kJ2X, kC2Y, kGround, end));
    const std::optional<QPointF> west = camera->pixelAt(end);
    const double margin = west ? west->x() / h.globe->width() : -9.0;
    QVERIFY2(margin > 0.03 && margin < 0.12,
             qPrintable(QStringLiteral("Zoom to Object leaves %1 of the view").arg(margin)));

    // A right drag orbits and opens no menu.
    const double headingBefore = camera->heading();
    bool menuOnDrag = false;
    QTimer watch;
    watch.setInterval(20);
    QObject::connect(&watch, &QTimer::timeout, [&] {
        if (auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget())) {
            menuOnDrag = true;
            menu->close();
        }
    });
    watch.start();
    QTest::mousePress(target, Qt::RightButton, Qt::NoModifier, local);
    for (int step = 1; step <= 6; ++step) {
        QMouseEvent move(QEvent::MouseMove, QPointF(local + QPoint(8 * step, 0)),
                         target->mapToGlobal(QPointF(local + QPoint(8 * step, 0))), Qt::NoButton,
                         Qt::RightButton, Qt::NoModifier);
        QCoreApplication::sendEvent(target, &move);
    }
    QTest::mouseRelease(target, Qt::RightButton, Qt::NoModifier, local + QPoint(48, 0));
    QTest::qWait(200);
    watch.stop();
    QVERIFY2(!menuOnDrag, "a right drag opened the menu");
    QVERIFY2(std::abs(camera->heading() - headingBefore) > 1.0,
             qPrintable(QStringLiteral("the right drag did not orbit (heading %1 -> %2)")
                            .arg(headingBefore)
                            .arg(camera->heading())));
}

namespace
{

/*!
 * \brief P4.6d: a GeoJSON in EPSG:4326 (the layer reprojects it to the canvas) in the test output,
 *        inside the model's extent: a line (id 1), a point (id 3) and a pair of points (id 4).
 */
QString writeGisPoints(const GeoFrame &frame, const QString &name)
{
    const auto position = [&](double x, double y) {
        double lon = 0.0;
        double lat = 0.0;
        frame.canvasToGeodetic(x, y, lon, lat);
        return QJsonArray{lon, lat};
    };
    const auto feature = [](int id, const QString &type, const QJsonArray &coordinates) {
        QJsonObject geometry;
        geometry.insert(QStringLiteral("type"), type);
        geometry.insert(QStringLiteral("coordinates"), coordinates);
        QJsonObject out;
        out.insert(QStringLiteral("type"), QStringLiteral("Feature"));
        out.insert(QStringLiteral("id"), id);
        out.insert(QStringLiteral("properties"), QJsonObject());
        out.insert(QStringLiteral("geometry"), geometry);
        return out;
    };
    QJsonArray features;
    features.append(
        feature(1, QStringLiteral("LineString"),
                QJsonArray{position(1161000.0, 7430060.0), position(1161200.0, 7430060.0)}));
    features.append(feature(3, QStringLiteral("Point"), position(1161100.0, 7430100.0)));
    features.append(
        feature(4, QStringLiteral("MultiPoint"),
                QJsonArray{position(1161300.0, 7430100.0), position(1161400.0, 7430100.0)}));
    QJsonObject collection;
    collection.insert(QStringLiteral("type"), QStringLiteral("FeatureCollection"));
    collection.insert(QStringLiteral("features"), features);
    const QString dir = outputDir() + QStringLiteral("/gis");
    QDir().mkpath(dir);
    const QString path = dir + QLatin1Char('/') + name + QStringLiteral(".geojson");
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return {};
    file.write(QJsonDocument(collection).toJson());
    return path;
}

} // namespace

void TestGlobeNetworkView::gisLayerFollowsItsLayerInThe3DView()
{
    // P4.6d (R14): a GIS layer's lines and points show in the 3D view and follow the layer (its
    // visibility, symbol, selection and removal) without the model's network being rebuilt.
    Harness h;
    QVERIFY(h.open());
    auto *layer = new GISVectorLayer(writeGisPoints(*h.globe->frame(), QStringLiteral("view")),
                                     QString(), h.ws);
    QVERIFY(layer->ogrLayer());
    h.canvas->addLayer(layer, false);
    const auto fills = [&] {
        std::vector<quint32> out;
        if (const auto vectors = h.globe->vectors())
            for (const NetworkChunk &chunk : vectors->chunks)
                for (const NetworkMarker &m : chunk.markers)
                    out.push_back(m.fill);
        std::sort(out.begin(), out.end());
        return out;
    };
    QTRY_COMPARE(fills().size(), std::size_t(3));
    QVERIFY(h.globe->vectors()->segmentCount() > 0);
    QCOMPARE(h.globe->sceneItem()->vectors(), h.globe->vectors());
    QVERIFY(h.globe->network());
    const quint64 network = h.globe->network()->revision;

    layer->setVisible(false);
    QTRY_VERIFY(!h.globe->vectors());
    QVERIFY(!h.globe->sceneItem()->vectors());
    layer->setVisible(true);
    QTRY_COMPARE(fills().size(), std::size_t(3));

    GISVectorSymbol symbol = layer->symbol();
    symbol.markerFill = QColor(10, 200, 30);
    layer->setSymbol(symbol);
    const quint32 green = pack(QColor(10, 200, 30));
    QTRY_COMPARE(fills(), (std::vector<quint32>{green, green, green}));

    QColor selection = PreferencesManager::instance()->selectionPen(QStringLiteral("node")).color();
    if (!selection.isValid())
        selection = QColor(Qt::yellow);
    layer->setSelectedFeatureIds({3});
    std::vector<quint32> expected{green, green, pack(selection)};
    std::sort(expected.begin(), expected.end());
    QTRY_COMPARE(fills(), expected);
    QCOMPARE(h.globe->network()->revision, network); // the model's network was not rebuilt

    OpenSWMMVisLayer *taken = h.canvas->takeLayer(int(h.canvas->layers().indexOf(layer)), false);
    QCOMPARE(taken, static_cast<OpenSWMMVisLayer *>(layer));
    QTRY_VERIFY(!h.globe->vectors());
    delete taken;
}

void TestGlobeNetworkView::gisPointsFollowTheTerrain()
{
    // P4.6d: the GIS points lie on the displayed surface: the datum plane without a terrain, the
    // terrain once it loads.
    Harness h;
    QVERIFY(h.open());
    auto *layer = new GISVectorLayer(writeGisPoints(*h.globe->frame(), QStringLiteral("terrain")),
                                     QString(), h.ws);
    QVERIFY(layer->ogrLayer());
    h.canvas->addLayer(layer, false);
    const auto heights = [&] {
        QList<double> out;
        if (const auto vectors = h.globe->vectors())
            for (const NetworkChunk &chunk : vectors->chunks)
                for (const NetworkMarker &m : chunk.markers)
                    out.append(
                        GeoFrame::geodeticFromEcef(
                            chunk.anchor + Vec3d(m.position[0], m.position[1], m.position[2]))
                            .height);
        return out;
    };
    const auto allAt = [&](double height) {
        const QList<double> all = heights();
        return all.size() == 3 && std::all_of(all.cbegin(), all.cend(), [&](double v) {
                   return std::abs(v - height) < 0.05;
               });
    };
    const auto describeHeights = [&] {
        QStringList out;
        for (const double v : heights())
            out.append(QString::number(v, 'f', 3));
        return out.join(QStringLiteral(", "));
    };
    const double datum = h.window->terrainDisplay()->baseHeight();
    QTRY_VERIFY2(allAt(datum),
                 qPrintable(QStringLiteral("datum %1: %2").arg(datum).arg(describeHeights())));

    const QString dem =
        writeGround(QStringLiteral("gis_ground.tif"), [](double, double) { return kGround; });
    QVERIFY(!dem.isEmpty());
    QVERIFY2(h.loadTerrain(dem, 0.0, 45.0), "the DEM never reached the 3D view");
    QTRY_VERIFY2(allAt(kGround), qPrintable(describeHeights()));
}

void TestGlobeNetworkView::resultChannelsReachThe3DView()
{
    // C3: what a results row's renderer and size channel give each feature in 2D (the override
    // cache restyleScene paints from) reaches the 3D view's result snapshot as its geometry
    // channels, beside the colors, and follows the step.
    const QString folder = outputDir() + QStringLiteral("/channels");
    QVERIFY(QDir().mkpath(folder));
    const QString inp = folder + QStringLiteral("/scene_network.inp");
    QFile::remove(inp);
    QVERIFY(QFile::copy(fixture(QStringLiteral("scene_network.inp")), inp));
    const QString out = folder + QStringLiteral("/scene_network.out");
    QCOMPARE(swmm_engine_run(inp.toUtf8().constData(),
                             (folder + QStringLiteral("/scene_network.rpt")).toUtf8().constData(),
                             out.toUtf8().constData(), nullptr),
             0);
    Harness h;
    QVERIFY(h.open());
    SWMMModelLayer *model = h.window->modelLayer();
    auto *results = new SWMMResultsLayer(out, model, h.ws);
    QList<QString> warnings, errors;
    QVERIFY2(results->openResults(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    QVERIFY(results->totalTimeSteps() >= 10);
    h.canvas->addLayer(results, true);
    results->setCurrentTimeStep(2);
    QVERIFY(QTest::qWaitFor([&] { return h.globe->network() && h.globe->resultColors(); }, 5000));
    using OpenSWMM::Render::FeatureSublayer;
    FeatureSublayer *junctions = results->featureSublayer(SWMMModelLayer::CatJunctions);
    FeatureSublayer *conduits = results->featureSublayer(SWMMModelLayer::CatConduits);
    QVERIFY(junctions && conduits && junctions->pointStyle() && conduits->lineStyle());
    junctions->setVisible(true);
    conduits->setVisible(true);

    // A feature's entry in the current network (the last of an index, as the builder picks it).
    const auto featureOf = [&](NetworkFeature::Kind kind, SWMMModelLayer::Category category,
                               const QString &name, int *row) {
        SWMMModelLayer::Category found = category;
        if (!model->findObjectLocation(name, &found, row) || found != category)
            return -1;
        const int soa = model->soaIndexAt(category, *row);
        const std::shared_ptr<const NetworkSnapshot> network = h.globe->network();
        int feature = -1;
        for (std::size_t f = 0; network && f < network->features.size(); ++f)
            if (network->features[f].kind == kind && network->features[f].index == soa)
                feature = int(f);
        return feature;
    };
    // A results change recolors (and may rebuild) the network: wait for colors of the current one.
    const auto recolorAfter = [&](const std::function<void()> &edit) {
        const std::shared_ptr<const ResultColorsSnapshot> before = h.globe->resultColors();
        const quint64 revision = before ? before->revision : 0;
        edit();
        return QTest::qWaitFor(
            [&] {
                const std::shared_ptr<const ResultColorsSnapshot> now = h.globe->resultColors();
                return now && now->revision != revision && h.globe->network() &&
                       now->networkRevision == h.globe->network()->revision;
            },
            3000);
    };
    QVERIFY(recolorAfter([] {}) || true); // settle the rows' showing
    int j2Row = -1;
    int c2Row = -1;
    int j2Feature =
        featureOf(NetworkFeature::Node, SWMMModelLayer::CatJunctions, QStringLiteral("J2"), &j2Row);
    int c2Feature =
        featureOf(NetworkFeature::Link, SWMMModelLayer::CatConduits, QStringLiteral("C2"), &c2Row);
    QVERIFY(j2Feature >= 0 && c2Feature >= 0);
    {
        // The default renderers classify colors only: nothing sized or dashed.
        const std::shared_ptr<const ResultColorsSnapshot> colors = h.globe->resultColors();
        QCOMPARE(colors->sizes.size(), colors->colors.size());
        QCOMPARE(colors->shapes.size(), colors->colors.size());
        QCOMPARE(colors->widths.size(), colors->colors.size());
        QCOMPARE(colors->dashes.size(), colors->colors.size());
        QCOMPARE(colors->sizes[std::size_t(j2Feature)], 0.0f);
        QCOMPARE(colors->shapes[std::size_t(j2Feature)], -1.0f);
        QCOMPARE(colors->widths[std::size_t(c2Feature)], 0.0f);
        QCOMPARE(colors->dashes[std::size_t(c2Feature)], -1.0f);
    }

    // The Junctions row's size channel on depth (0..1 m -> 10..30 px): J2's glyph takes 2D's
    // override diameter at this step and the next.
    OpenSWMM::Render::SizeChannel channel = junctions->pointStyle()->sizeChannel();
    channel.enabled = true;
    channel.attribute = QStringLiteral("depth");
    channel.rangeMode = OpenSWMM::Render::RangeMode::FixedUser;
    channel.userMin = 0.0;
    channel.userMax = 1.0;
    channel.minPx = 10.0;
    channel.maxPx = 30.0;
    QVERIFY(recolorAfter([&] { junctions->pointStyle()->setSizeChannel(channel); }));
    j2Feature =
        featureOf(NetworkFeature::Node, SWMMModelLayer::CatJunctions, QStringLiteral("J2"), &j2Row);
    c2Feature =
        featureOf(NetworkFeature::Link, SWMMModelLayer::CatConduits, QStringLiteral("C2"), &c2Row);
    QVERIFY(j2Feature >= 0 && c2Feature >= 0);
    const double sizedAt2 = results->featureSizeOverride(SWMMModelLayer::CatJunctions, j2Row);
    QVERIFY2(sizedAt2 >= 10.0 && sizedAt2 <= 30.0, qPrintable(QString::number(sizedAt2)));
    QCOMPARE(h.globe->resultColors()->sizes[std::size_t(j2Feature)], float(sizedAt2));
    QVERIFY(recolorAfter([&] { results->setCurrentTimeStep(6); }));
    const double sizedAt6 = results->featureSizeOverride(SWMMModelLayer::CatJunctions, j2Row);
    QVERIFY(sizedAt6 >= 10.0 && sizedAt6 <= 30.0);
    QCOMPARE(h.globe->resultColors()->sizes[std::size_t(j2Feature)], float(sizedAt6));

    // Single-symbol renderers author their geometry: J2 square (the size channel keeps the size),
    // C2 4 px wide and dashed, as 2D paints them.
    using OpenSWMM::Render::SymbolLayer;
    using OpenSWMM::Render::SymbolLayerKind;
    using OpenSWMM::Render::SymbolStyle;
    SymbolStyle square;
    square.layers.append(SymbolLayer());
    square.layers.last().kind = SymbolLayerKind::SimpleMarker;
    square.layers.last().props.insert(QStringLiteral("shape"),
                                      int(OpenSWMM::Render::PointFeatureSublayerStyle::Square));
    square.layers.last().props.insert(QStringLiteral("size"), 20.0);
    square.layers.last().props.insert(QStringLiteral("color"), QColor(10, 120, 240));
    SymbolStyle dashed;
    dashed.layers.append(SymbolLayer());
    dashed.layers.last().kind = SymbolLayerKind::SimpleLine;
    dashed.layers.last().props.insert(QStringLiteral("width"), 4.0);
    dashed.layers.last().props.insert(QStringLiteral("dash"), int(Qt::DashLine));
    dashed.layers.last().props.insert(QStringLiteral("color"), QColor(240, 120, 10));
    QVERIFY(recolorAfter([&] {
        results->setKindRenderer(SWMMModelLayer::CatJunctions,
                                 std::make_unique<OpenSWMM::Render::SingleSymbolRenderer>(square));
        results->setKindRenderer(SWMMModelLayer::CatConduits,
                                 std::make_unique<OpenSWMM::Render::SingleSymbolRenderer>(dashed));
    }));
    {
        const std::shared_ptr<const ResultColorsSnapshot> colors = h.globe->resultColors();
        QCOMPARE(colors->shapes[std::size_t(j2Feature)],
                 float(int(OpenSWMM::Render::MarkerShape::Square)));
        QCOMPARE(colors->sizes[std::size_t(j2Feature)],
                 float(results->featureSizeOverride(SWMMModelLayer::CatJunctions, j2Row)));
        QCOMPARE(results->featureWidthOverride(SWMMModelLayer::CatConduits, c2Row), 4.0);
        QCOMPARE(colors->widths[std::size_t(c2Feature)], 8.0f); // max(3, 2 x 4): the 3D line's
        QCOMPARE(results->featureDashOverride(SWMMModelLayer::CatConduits, c2Row),
                 int(Qt::DashLine));
        QCOMPARE(colors->dashes[std::size_t(c2Feature)],
                 float(int(Qt::DashLine))); // the Qt::PenStyle code; the shaders own the periods
    }

    // The Junctions row hidden: J2 keeps its own size and shape again.
    QVERIFY(recolorAfter([&] { junctions->setVisible(false); }));
    j2Feature =
        featureOf(NetworkFeature::Node, SWMMModelLayer::CatJunctions, QStringLiteral("J2"), &j2Row);
    QVERIFY(j2Feature >= 0);
    QCOMPARE(h.globe->resultColors()->sizes[std::size_t(j2Feature)], 0.0f);
    QCOMPARE(h.globe->resultColors()->shapes[std::size_t(j2Feature)], -1.0f);
}

void TestGlobeNetworkView::aSymbolEditRepaintsOnlyTheDrapeItChanges()
{
    // Owner 2026-12-09 (W, 2026-12-10): a kind's symbol edit rebuilds the network (B1); the
    // subcatchments' ground decal (its colors are rebuilt with the network) changes for the
    // subcatchments' symbol only, the one kind it paints.
    Harness h;
    QVERIFY(h.open());
    SWMMModelLayer *model = h.window->modelLayer();
    QVERIFY(model->showSubcatchments());
    QVERIFY2(QTest::qWaitFor([&] { return hashOfCatchments(*h.globe) != 0; }, 5000),
             "the globe drapes nothing");
    const auto rebuildAfter = [&](const std::function<void()> &edit) {
        const std::shared_ptr<const NetworkSnapshot> before = h.globe->network();
        const quint64 revision = before ? before->revision : 0;
        edit();
        return QTest::qWaitFor(
            [&] {
                const std::shared_ptr<const NetworkSnapshot> now = h.globe->network();
                return now && now->revision != revision;
            },
            3000);
    };
    const quint64 before = hashOfCatchments(*h.globe);

    // Other kinds' symbols and a link kind's arrows: the network rebuilds, the decal stays.
    SWMMElementSymbol junction = model->junctionSymbol();
    junction.size += 2.0;
    QVERIFY2(rebuildAfter([&] { model->setJunctionSymbol(junction); }),
             "a junction's symbol rebuilt no network");
    SWMMElementSymbol conduit = model->conduitSymbol();
    conduit.fillColor = QColor(200, 30, 160);
    QVERIFY2(rebuildAfter([&] { model->setConduitSymbol(conduit); }),
             "a conduit's symbol rebuilt no network");
    const bool arrows = model->linkArrowsEnabled(SWMMModelLayer::CatConduits);
    QVERIFY2(
        rebuildAfter([&] { model->setLinkArrowsEnabled(SWMMModelLayer::CatConduits, !arrows); }),
        "the conduits' arrows rebuilt no network");
    QVERIFY2(hashOfCatchments(*h.globe) == before,
             "another kind's symbol recolored the subcatchments' decal");

    // The subcatchments' fill: the decal recolors.
    SWMMElementSymbol subcatchment = model->subcatchmentSymbol();
    subcatchment.fillColor = QColor(230, 40, 40);
    QVERIFY2(rebuildAfter([&] { model->setSubcatchmentSymbol(subcatchment); }),
             "the subcatchments' symbol rebuilt no network");
    QVERIFY2(QTest::qWaitFor([&] { return hashOfCatchments(*h.globe) != before; }, 5000),
             "the subcatchments' fill recolored no decal");
}

QTEST_MAIN(TestGlobeNetworkView)
#include "test_globe_network_view.moc"
