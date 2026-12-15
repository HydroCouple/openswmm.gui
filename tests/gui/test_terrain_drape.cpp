/**
 * @file      test_terrain_drape.cpp
 * @brief     3D globe viewer P3.5: the document's polygon fills and rasters draped on the imagery.
 * @details   P3 sub-plan section 4 (test_terrain_drape). A real project window on scene_network.inp
 *            (EPSG:3857) with the 3D Scene shown; the composed tile images are read from the view's
 *            imagery source (GlobeView::imagery) at the pixel of a known canvas point, zoom 17:
 *            - W (owner 2026-12-10): the model's subcatchment S1 is the view's ground decal
 *              (GlobeView::catchments, catchmentColors; test_scene_catchments paints it), no longer
 *              painted into the imagery: the tile under S1 shows the bundled world as beside it; the
 *              decal's color is the symbol's fill, none with the kind hidden or extruded, at layer
 *              opacity 0.5 the fill at half alpha.
 *            - A GIS polygon layer the test writes (GeoPackage in EPSG:3857) shows its symbol's
 *              fill; hidden, it drapes nothing; where it overlaps S1 the imagery holds its fill
 *              alone (the decal draws over the imagery).
 *            - A 3-band raster the test writes in EPSG:25832 is draped in place: its marked block's
 *              color at the block's center, its ground color beside it, the world outside it.
 *            - The attribution names the tile layers only (none here).
 *            Fixtures go to tests/output/globe3d/p3/drape.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "layers/gisrasterlayer.h"
#include "layers/gisvectorlayer.h"
#include "layers/swmmmodellayer.h"
#include "layers/wmslayer.h"
#include "layers/wmtslayer.h"
#include "map/mapcanvas.h"
#include "project/openswmmvisworkspace.h"
#include "scene/basemaptilesource.h"
#include "scene/geoframe.h"
#include "scene/catchmentsnapshot.h"
#include "scene/globeview.h"
#include "scene/meshsnapshot.h"
#include "scene/scenemath.h"
#include "scene/tilepyramid.h"
#include "swmmvisprojectwindow.h"

#include <QBrush>
#include <QBuffer>
#include <QColor>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QHostAddress>
#include <QImage>
#include <QPen>
#include <QSettings>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>
#include <QUrl>
#include <QUrlQuery>

#include <gdal_priv.h>
#include <ogr_spatialref.h>
#include <ogrsf_frmts.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

using namespace openswmmvis::scene;

namespace
{

constexpr int kZoom = 17; ///< Tiles about 175 m wide over the model.
constexpr int kTileSize = 256;
constexpr int kTolerance = 6; ///< Per channel: resampling and premultiplied rounding.

/*! \brief scene_network.inp's subcatchment S1 (EPSG:3857). */
constexpr double kS1West = 1160800.0;
constexpr double kS1East = 1160950.0;
constexpr double kS1South = 7429800.0;
constexpr double kS1North = 7429950.0;
/*! \brief The GIS layer's squares: one clear of the model, one inside S1. */
const QRectF kSquareClear(1161000.0, 7429700.0, 100.0, 100.0);
const QRectF kSquareInS1(1160850.0, 7429850.0, 50.0, 50.0);

QString fixture(const QString &name)
{
    return QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral("."))).filePath(name);
}

QString outputDir()
{
    const QString dir = QStringLiteral(SWMMVIS_GLOBE_TEST_OUTPUT) + QStringLiteral("/drape");
    QDir().mkpath(dir);
    return dir;
}

/*! \brief A shown project window on scene_network.inp with the 3D Scene. */
struct Harness {
    OpenSWMMVisWorkspace *ws = nullptr;
    SWMMVisProjectWindow *window = nullptr;
    MapCanvas *canvas = nullptr;
    GlobeView *globe = nullptr;
    SWMMModelLayer *model = nullptr;

    bool open()
    {
        ws = OpenSWMMVisWorkspace::newInstance(QString(), nullptr);
        window =
            new SWMMVisProjectWindow(ws, fixture(QStringLiteral("scene_network.inp")), nullptr);
        QList<QString> warnings, errors;
        if (!window->loadModel(warnings, errors))
            return false;
        window->resize(900, 700);
        window->show();
        if (!QTest::qWaitForWindowExposed(window))
            return false;
        canvas = window->canvas();
        model = window->modelLayer();
        window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Scene3D);
        globe = window->globeView();
        QTest::qWait(50);
        return canvas && model && globe && globe->frame() && globe->frame()->isGlobe();
    }
    ~Harness()
    {
        delete window;
        delete ws;
    }
};

/*! \brief The tile at kZoom under a canvas point and the point's pixel in its image. */
struct TilePixel {
    TileId tile;
    QPoint pixel;
};

std::optional<TilePixel> tilePixelOf(const GeoFrame &frame, double x, double y)
{
    double lon = 0.0;
    double lat = 0.0;
    if (!frame.canvasToGeodetic(x, y, lon, lat))
        return std::nullopt;
    const TileId tile = TilePyramid::tileAt(lon, lat, kZoom);
    const TileBounds b = TilePyramid::bounds(tile);
    const double yNorth = std::asinh(std::tan(b.north * kDegree));
    const double ySouth = std::asinh(std::tan(b.south * kDegree));
    const double yAt = std::asinh(std::tan(lat * kDegree));
    const int px = int((lon - b.west) / (b.east - b.west) * kTileSize);
    const int py = int((yNorth - yAt) / (yNorth - ySouth) * kTileSize);
    return TilePixel{tile,
                     QPoint(std::clamp(px, 0, kTileSize - 1), std::clamp(py, 0, kTileSize - 1))};
}

/*!
 * \brief The composed image's pixel at \p at, once the view's pending sync ran and the tile was
 *        composed; invalid after 15 s. The tile is asked for every turn: the scene's own frames may
 *        drop a queued ask.
 */
QColor composedPixel(GlobeView &globe, const TilePixel &at)
{
    QTest::qWait(20); // the imagery sync timer (0 ms)
    BasemapTileSource *imagery = globe.imagery();
    QElapsedTimer clock;
    clock.start();
    while (clock.elapsed() < 15000) {
        if (const auto image = imagery->tileImage(at.tile, true); image && !image->levels.empty())
            return image->levels[0].pixelColor(at.pixel);
        imagery->endFrame();
        QTest::qWait(10);
    }
    return {};
}

/*! \brief The composed pixel under canvas point (x, y); invalid when not placed or composed. */
QColor pixelAt(GlobeView &globe, double x, double y)
{
    const auto at = tilePixelOf(*globe.frame(), x, y);
    return at ? composedPixel(globe, *at) : QColor();
}

bool near(const QColor &a, const QColor &b, int tolerance = kTolerance)
{
    return a.isValid() && b.isValid() && std::abs(a.red() - b.red()) <= tolerance &&
           std::abs(a.green() - b.green()) <= tolerance &&
           std::abs(a.blue() - b.blue()) <= tolerance;
}

QString describe(const QColor &c)
{
    return c.isValid() ? QStringLiteral("(%1, %2, %3, %4)")
                             .arg(c.red())
                             .arg(c.green())
                             .arg(c.blue())
                             .arg(c.alpha())
                       : QStringLiteral("invalid");
}

QByteArray mismatch(const char *what, const QColor &got, const QColor &expected)
{
    return QStringLiteral("%1: %2, expected %3")
        .arg(QLatin1String(what), describe(got), describe(expected))
        .toUtf8();
}

QString wktOf(int epsg)
{
    OGRSpatialReference srs;
    srs.importFromEPSG(epsg);
    char *wkt = nullptr;
    srs.exportToWkt(&wkt);
    const QString out = QString::fromUtf8(wkt);
    CPLFree(wkt);
    return out;
}

/*! \brief A GeoPackage in EPSG:3857 holding \p squares as polygons; empty on failure. */
QString writeSquares(const QString &name, const QList<QRectF> &squares)
{
    GDALAllRegister();
    GDALDriver *driver = GetGDALDriverManager()->GetDriverByName("GPKG");
    if (!driver)
        return {};
    const QString path = outputDir() + QLatin1Char('/') + name + QStringLiteral(".gpkg");
    QFile::remove(path);
    GDALDataset *ds = driver->Create(path.toUtf8().constData(), 0, 0, 0, GDT_Unknown, nullptr);
    if (!ds)
        return {};
    OGRSpatialReference srs;
    srs.importFromEPSG(3857);
    srs.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    OGRLayer *layer = ds->CreateLayer("squares", &srs, wkbPolygon, nullptr);
    bool ok = layer != nullptr;
    for (const QRectF &r : squares) {
        if (!ok)
            break;
        OGRLinearRing ring;
        ring.addPoint(r.left(), r.top());
        ring.addPoint(r.right(), r.top());
        ring.addPoint(r.right(), r.bottom());
        ring.addPoint(r.left(), r.bottom());
        ring.addPoint(r.left(), r.top());
        OGRPolygon polygon;
        polygon.addRing(&ring);
        OGRFeature *feature = OGRFeature::CreateFeature(layer->GetLayerDefn());
        feature->SetGeometry(&polygon);
        ok = layer->CreateFeature(feature) == OGRERR_NONE;
        OGRFeature::DestroyFeature(feature);
    }
    GDALClose(ds);
    return ok ? path : QString();
}

/*!
 * \brief A 3-band byte GeoTIFF in EPSG:25832, \p size pixels of \p meters each, centered on
 *        (cx, cy): \p ground everywhere but the central 8 x 8 block, which is \p mark.
 */
QString writeRgbRaster(const QString &name, double cx, double cy, int size, double meters,
                       const QColor &ground, const QColor &mark)
{
    GDALAllRegister();
    GDALDriver *driver = GetGDALDriverManager()->GetDriverByName("GTiff");
    if (!driver)
        return {};
    const QString path = outputDir() + QLatin1Char('/') + name;
    GDALDataset *ds = driver->Create(path.toUtf8().constData(), size, size, 3, GDT_Byte, nullptr);
    if (!ds)
        return {};
    const double half = size * meters / 2.0;
    double geo[6] = {cx - half, meters, 0.0, cy + half, 0.0, -meters};
    ds->SetGeoTransform(geo);
    ds->SetProjection(wktOf(25832).toUtf8().constData());
    const int low = size / 2 - 4;
    const int high = size / 2 + 4;
    std::vector<GByte> buffer(size_t(size) * size_t(size));
    CPLErr written = CE_None;
    for (int band = 1; band <= 3 && written == CE_None; ++band) {
        const auto channel = [band](const QColor &c) {
            return GByte(band == 1 ? c.red() : band == 2 ? c.green() : c.blue());
        };
        for (int r = 0; r < size; ++r)
            for (int c = 0; c < size; ++c)
                buffer[size_t(r) * size_t(size) + size_t(c)] =
                    channel(r >= low && r < high && c >= low && c < high ? mark : ground);
        written = ds->GetRasterBand(band)->RasterIO(GF_Write, 0, 0, size, size, buffer.data(), size,
                                                    size, GDT_Byte, 0, 0);
    }
    GDALClose(ds);
    return written == CE_None ? path : QString();
}

/*! \brief EPSG:25832 and EPSG:3857 either way (x east, y north). */
bool transformPoint(int fromEpsg, int toEpsg, double &x, double &y)
{
    OGRSpatialReference from;
    OGRSpatialReference to;
    from.importFromEPSG(fromEpsg);
    to.importFromEPSG(toEpsg);
    from.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    to.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    const std::unique_ptr<OGRCoordinateTransformation> t(
        OGRCreateCoordinateTransformation(&from, &to));
    return t && t->Transform(1, &x, &y);
}

// ---------------------------------------------------------------------------------------------
// I1 (owner 2026-12-11): OGC services on localhost, for the WMTS and WMS layers' drapes.

constexpr double kMercatorHalf = 20037508.3427892; ///< Web Mercator's extent, meters.
constexpr double kUtmLeft = 120000.0;              ///< The EPSG:25832 set's top-left corner.
constexpr double kUtmTop = 6500000.0;
constexpr double kUtmTopResolution = 1638.4; ///< Meters a pixel at its coarsest level.
constexpr int kUtmLevels = 14;               ///< Down to 0.2 m a pixel.
constexpr double kBoxLeft = 800000.0; ///< A Web Mercator set off the pyramid: its own origin.
constexpr double kBoxTop = 7600000.0;

/*! \brief Web Mercator's standard scale denominator of zoom \p z (OGC 0.28 mm pixel). */
double mercatorScaleDenominator(int z)
{
    return 559082264.0287178 / double(1 << z);
}

/*!
 * \brief An OGC KVP service on localhost: each request's query goes to \p paint, whose image
 *        answers it as a PNG (a null image: 404 Not Found). The requests are kept with their
 *        User-Agent: the globe's own are told from the 2D canvas's by BasemapTileSource::kUserAgent.
 */
class OgcServer : public QTcpServer
{
public:
    using Painter = std::function<QImage(const QUrlQuery &)>;
    struct Hit {
        QUrlQuery query;
        QString userAgent;
    };

    explicit OgcServer(Painter paint) : m_paint(std::move(paint))
    {
        listen(QHostAddress::LocalHost);
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket *socket = nextPendingConnection()) {
                connect(socket, &QTcpSocket::readyRead, socket, [this, socket] { answer(socket); });
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
    }
    [[nodiscard]] QString url() const
    {
        return QStringLiteral("http://127.0.0.1:%1/ogc").arg(serverPort());
    }
    /*! \brief The globe's first request holding every key and value of \p wanted, if any. */
    [[nodiscard]] std::optional<QUrlQuery>
    globeQueryWith(const QList<QPair<QString, QString>> &wanted) const
    {
        for (const Hit &hit : hits) {
            if (hit.userAgent != QLatin1String(BasemapTileSource::kUserAgent))
                continue;
            bool all = true;
            for (const auto &[key, value] : wanted)
                all = all && hit.query.queryItemValue(key, QUrl::FullyDecoded) == value;
            if (all)
                return hit.query;
        }
        return std::nullopt;
    }
    [[nodiscard]] QByteArray describeHits() const
    {
        QStringList out;
        for (const Hit &hit : hits)
            out.append(hit.userAgent + QStringLiteral(": ") +
                       hit.query.toString(QUrl::FullyDecoded));
        return out.join(QLatin1Char('\n')).toUtf8();
    }

    QList<Hit> hits;

private:
    void answer(QTcpSocket *socket)
    {
        const QByteArray request = socket->readAll();
        if (socket->property("answered").toBool())
            return;
        socket->setProperty("answered", true);
        const QList<QByteArray> lines = request.split('\n');
        const QList<QByteArray> words = lines.value(0).trimmed().split(' ');
        const QUrl target(words.size() >= 2 ? QString::fromUtf8(words[1]) : QString());
        Hit hit;
        hit.query = QUrlQuery(target.query(QUrl::FullyEncoded));
        for (const QByteArray &line : lines)
            if (line.toLower().startsWith("user-agent:")) // Qt 6.9 sends lowercase names
                hit.userAgent = QString::fromUtf8(line.mid(11).trimmed());
        hits.append(hit);
        QByteArray png;
        QBuffer buffer(&png);
        const QImage image = m_paint(hit.query);
        if (image.isNull() || !image.save(&buffer, "PNG")) {
            socket->write("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n"
                          "Connection: close\r\n\r\n");
        } else {
            socket->write("HTTP/1.1 200 OK\r\nContent-Type: image/png\r\nContent-Length: " +
                          QByteArray::number(png.size()) + "\r\nConnection: close\r\n\r\n" + png);
        }
        socket->disconnectFromHost();
    }

    Painter m_paint;
};

/*! \brief One 256 x 256 WMTS matrix \p id of \p resolution units a pixel from (\p left, \p top). */
WMTSTileMatrix matrixOf(const QString &id, double resolution, double left, double top, int count)
{
    WMTSTileMatrix m;
    m.identifier = id;
    m.scaleDenominator = resolution / 0.00028;
    m.topLeftX = left;
    m.topLeftY = top;
    m.matrixWidth = count;
    m.matrixHeight = count;
    return m;
}

/*! \brief The GoogleMapsCompatible set with matrices named "L0".."L19", its CRS as a URN. */
WMTSTileMatrixSet mercatorSet()
{
    WMTSTileMatrixSet set;
    set.identifier = QStringLiteral("GoogleMapsCompatible");
    set.crsIdentifier = QStringLiteral("urn:ogc:def:crs:EPSG:6.18:3:3857");
    for (int z = 0; z <= 19; ++z)
        set.matrices.append(matrixOf(QStringLiteral("L%1").arg(z),
                                     mercatorScaleDenominator(z) * 0.00028, -kMercatorHalf,
                                     kMercatorHalf, 1 << z));
    return set;
}

/*! \brief An EPSG:25832 set over Denmark: kUtmLevels levels halving from kUtmTopResolution. */
WMTSTileMatrixSet utmSet()
{
    WMTSTileMatrixSet set;
    set.identifier = QStringLiteral("View1");
    set.crsIdentifier = QStringLiteral("EPSG:25832");
    for (int k = 0; k < kUtmLevels; ++k)
        set.matrices.append(matrixOf(QStringLiteral("L%1").arg(k),
                                     kUtmTopResolution / double(1 << k), kUtmLeft, kUtmTop,
                                     4 << k));
    return set;
}

/*! \brief An EPSG:3857 set with its own origin (off the globe's pyramid), utmSet's levels. */
WMTSTileMatrixSet mercatorBoxSet()
{
    WMTSTileMatrixSet set;
    set.identifier = QStringLiteral("DenmarkBox");
    set.crsIdentifier = QStringLiteral("EPSG:3857");
    for (int k = 0; k < kUtmLevels; ++k)
        set.matrices.append(matrixOf(QStringLiteral("L%1").arg(k),
                                     kUtmTopResolution / double(1 << k), kBoxLeft, kBoxTop,
                                     4 << k));
    return set;
}

/*! \brief A WMTS service of \p layerIds on \p set (style "default", PNG). */
WMTSServiceInfo wmtsService(const QStringList &layerIds, const WMTSTileMatrixSet &set)
{
    WMTSServiceInfo info;
    info.title = QStringLiteral("Test WMTS");
    for (const QString &id : layerIds) {
        WMTSLayerInfo layer;
        layer.identifier = id;
        layer.title = id;
        layer.formats = {QStringLiteral("image/png")};
        layer.tileMatrixSetIds = {set.identifier};
        layer.styles = {QStringLiteral("default")};
        info.layers.append(layer);
    }
    info.tileMatrixSets.append(set);
    return info;
}

/*! \brief A WMS 1.3.0 service of the layers "aerial" and "roads" in \p crsIdentifiers. */
WMSServiceInfo wmsService(const QStringList &crsIdentifiers)
{
    WMSServiceInfo info;
    info.title = QStringLiteral("Test WMS");
    info.version = QStringLiteral("1.3.0");
    info.imageFormats = {QStringLiteral("image/png")};
    for (const char *name : {"aerial", "roads"}) {
        WMSLayerInfo layer;
        layer.name = QLatin1String(name);
        layer.title = layer.name;
        layer.crsIdentifiers = crsIdentifiers;
        info.layers.append(layer);
    }
    return info;
}

/*! \brief A WMTS layer on \p server with \p info, showing \p layerId on \p set. */
WMTSLayer *wmtsLayer(const OgcServer &server, const WMTSServiceInfo &info, const QString &layerId,
                     const QString &set, OpenSWMMVisWorkspace *ws)
{
    auto *layer = new WMTSLayer(QUrl(server.url()), ws);
    layer->setServiceInfo(info);
    layer->setActiveLayerId(layerId);
    layer->setActiveTileMatrixSet(set);
    layer->setActiveStyle(QStringLiteral("default"));
    layer->setImageFormat(QStringLiteral("image/png"));
    return layer;
}

QImage solidImage(const QColor &color, int width = kTileSize, int height = kTileSize)
{
    QImage image(width, height, QImage::Format_ARGB32);
    image.fill(color);
    return image;
}

/*!
 * \brief The GetTile's tile painted by \p colorAt(x, y) in the set's CRS, for a set whose level
 *        "Lk" has \p resolutionTop / 2^k units a pixel from (\p left, \p top).
 */
template <typename ColorAt>
QImage paintTile(const QUrlQuery &q, double resolutionTop, double left, double top, ColorAt colorAt)
{
    const QString matrix = q.queryItemValue(QStringLiteral("TILEMATRIX"));
    if (!matrix.startsWith(QLatin1Char('L')))
        return {};
    const double resolution = resolutionTop / double(1 << matrix.mid(1).toInt());
    const double tileLeft =
        left + q.queryItemValue(QStringLiteral("TILECOL")).toInt() * kTileSize * resolution;
    const double tileTop =
        top - q.queryItemValue(QStringLiteral("TILEROW")).toInt() * kTileSize * resolution;
    QImage image(kTileSize, kTileSize, QImage::Format_ARGB32);
    for (int j = 0; j < kTileSize; ++j)
        for (int i = 0; i < kTileSize; ++i)
            image.setPixelColor(
                i, j, colorAt(tileLeft + (i + 0.5) * resolution, tileTop - (j + 0.5) * resolution));
    return image;
}

/*! \brief A GetMap's pixels as longitude and latitude: EPSG:3857, or EPSG:4326 in 1.3.0's order. */
struct GetMapGrid {
    bool mercator = false;
    double x0 = 0.0, y0 = 0.0, x1 = 0.0, y1 = 0.0; ///< The BBOX as x (east) then y (north).
    int width = 0, height = 0;

    static std::optional<GetMapGrid> of(const QUrlQuery &q)
    {
        GetMapGrid g;
        QString crs = q.queryItemValue(QStringLiteral("CRS"));
        if (crs.isEmpty())
            crs = q.queryItemValue(QStringLiteral("SRS"));
        const QStringList bbox = q.queryItemValue(QStringLiteral("BBOX")).split(QLatin1Char(','));
        g.width = q.queryItemValue(QStringLiteral("WIDTH")).toInt();
        g.height = q.queryItemValue(QStringLiteral("HEIGHT")).toInt();
        if (bbox.size() != 4 || g.width <= 0 || g.height <= 0)
            return std::nullopt;
        double v[4];
        for (int k = 0; k < 4; ++k)
            v[k] = bbox[k].toDouble();
        if (crs == QLatin1String("EPSG:3857")) {
            g.mercator = true;
            g.x0 = v[0], g.y0 = v[1], g.x1 = v[2], g.y1 = v[3];
        } else if (crs == QLatin1String("EPSG:4326")) {
            g.x0 = v[1], g.y0 = v[0], g.x1 = v[3], g.y1 = v[2]; // lat, lon
        } else {
            return std::nullopt;
        }
        return g;
    }
    void lonLatAt(int i, int j, double &lon, double &lat) const
    {
        const double x = x0 + (i + 0.5) / width * (x1 - x0);
        const double y = y1 - (j + 0.5) / height * (y1 - y0);
        if (mercator) {
            lon = x / GeoFrame::kSemiMajor / kDegree;
            lat = std::atan(std::sinh(y / GeoFrame::kSemiMajor)) / kDegree;
        } else {
            lon = x;
            lat = y;
        }
    }
};

} // namespace

class TestTerrainDrape : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    void subcatchmentFillsShowTheirColor();
    void extrudedFillsLeaveTheDrape();
    void polygonLayerFillsHideAndOrder();
    void rasterInUtmDrapesInPlace();
    void aMercatorWmtsLayerIsFetchedInTheGlobe();
    void aUtmWmtsLayerIsDrawnInPlace();
    void aWebMercatorSetOffThePyramidIsDrawn();
    void aWmsLayerIsDrawnInTheGlobe();
};

void TestTerrainDrape::initTestCase()
{
    QCoreApplication::setOrganizationName(QStringLiteral("OpenSWMMTerrainDrapeTests"));
    QCoreApplication::setApplicationName(QStringLiteral("TerrainDrape"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                       QStringLiteral(SWMMVIS_GLOBE_TEST_OUTPUT) + QStringLiteral("/settings"));
    QSettings().clear();
}

void TestTerrainDrape::subcatchmentFillsShowTheirColor()
{
    // W (owner 2026-12-10): the fills are the subcatchments' ground decal, not the imagery's.
    Harness h;
    QVERIFY(h.open());
    QVERIFY(h.model->showSubcatchments());
    h.window->terrainDisplay()->setWorldBasemap(
        true); // the world under S1 (P4.7 R23: off by default)
    SWMMElementSymbol symbol = h.model->subcatchmentSymbol();
    symbol.fillColor = QColor(230, 40, 40);
    h.model->setSubcatchmentSymbol(symbol);
    const QColor fill = symbol.fillColor;
    const auto decalColor = [&]() -> QColor {
        const std::shared_ptr<const MeshColorsSnapshot> colors = h.globe->catchmentColors();
        if (!colors || colors->colors.empty())
            return QColor();
        const quint32 c = colors->colors.front();
        return QColor(int(c & 0xff), int((c >> 8) & 0xff), int((c >> 16) & 0xff), int(c >> 24));
    };
    QTRY_VERIFY2(near(decalColor(), fill), mismatch("the decal", decalColor(), fill));
    QVERIFY(h.globe->catchments() && h.globe->catchments()->rows.size() == 1);
    QCOMPARE(decalColor().alpha(), 255);

    // The imagery under S1 is the world, as beside it.
    const double cx = (kS1West + kS1East) / 2.0;
    const double cy = (kS1South + kS1North) / 2.0;
    const QColor inside = pixelAt(*h.globe, cx, cy);
    const QColor beside = pixelAt(*h.globe, kS1West - 100.0, cy);
    QVERIFY2(beside.isValid() && !near(beside, fill),
             qPrintable(QStringLiteral("beside S1: ") + describe(beside)));
    QVERIFY2(near(inside, beside), mismatch("the imagery under S1", inside, beside));

    h.model->setShowSubcatchments(false);
    QTRY_VERIFY2(!h.globe->catchments(), "the kind hidden, the decal stays");
    h.model->setShowSubcatchments(true);
    QTRY_VERIFY(h.globe->catchments());

    h.model->setOpacity(0.5);
    QTRY_VERIFY2(near(decalColor(), fill) && decalColor().alpha() == 128,
                 mismatch("layer opacity 0.5", decalColor(), QColor(230, 40, 40, 128)));

    QVERIFY(h.globe->imageryNames().isEmpty()); // attribution: the tile layers only
}

void TestTerrainDrape::extrudedFillsLeaveTheDrape()
{
    // Owner 2026-12-09 (EX5): an extruded subcatchment's cap carries its fill (the extrusion
    // pass), so the ground decal leaves it out, through the symbol change alone (B1); off, it is
    // back.
    Harness h;
    QVERIFY(h.open());
    SWMMElementSymbol symbol = h.model->subcatchmentSymbol();
    symbol.fillColor = QColor(230, 40, 40);
    h.model->setSubcatchmentSymbol(symbol);
    const auto decalColor = [&]() -> QColor {
        const std::shared_ptr<const MeshColorsSnapshot> colors = h.globe->catchmentColors();
        if (!colors || colors->colors.empty())
            return QColor();
        const quint32 c = colors->colors.front();
        return QColor(int(c & 0xff), int((c >> 8) & 0xff), int((c >> 16) & 0xff), int(c >> 24));
    };
    QTRY_VERIFY2(near(decalColor(), symbol.fillColor),
                 mismatch("inside S1", decalColor(), symbol.fillColor));

    symbol.extrusionEnabled = true;
    h.model->setSubcatchmentSymbol(symbol);
    QTRY_VERIFY2(!h.globe->catchments() && !h.globe->catchmentColors(),
                 "extruded, the decal stays");

    symbol.extrusionEnabled = false;
    h.model->setSubcatchmentSymbol(symbol);
    QTRY_VERIFY2(near(decalColor(), symbol.fillColor),
                 mismatch("extrusion off", decalColor(), symbol.fillColor));
    QVERIFY(h.globe->catchments() && h.globe->catchments()->rows.size() == 1);
}

void TestTerrainDrape::polygonLayerFillsHideAndOrder()
{
    Harness h;
    QVERIFY(h.open());
    const QString path = writeSquares(QStringLiteral("squares"), {kSquareClear, kSquareInS1});
    QVERIFY2(!path.isEmpty(), "the GeoPackage");
    auto *vector = new GISVectorLayer(path, {}, h.ws);
    h.canvas->addLayer(vector, false);
    const QColor blue(30, 60, 230);
    GISVectorSymbol symbol = vector->symbol();
    symbol.polygonFill = QBrush(blue);
    symbol.polygonOutline = QPen(Qt::NoPen);
    vector->setSymbol(symbol);

    const QPointF clear = kSquareClear.center();
    const QColor filled = pixelAt(*h.globe, clear.x(), clear.y());
    QVERIFY2(near(filled, blue), mismatch("the square's center", filled, blue));
    vector->setVisible(false);
    const QColor hidden = pixelAt(*h.globe, clear.x(), clear.y());
    QVERIFY2(hidden.isValid() && !near(hidden, blue),
             qPrintable(QStringLiteral("hidden layer: ") + describe(hidden)));
    vector->setVisible(true);

    // Where the second square lies inside S1 the imagery holds the GIS fill alone: the model's
    // fill is the ground decal's (W), drawn over the imagery whatever the layer order.
    const QPointF overlap = kSquareInS1.center();
    const QColor upper = pixelAt(*h.globe, overlap.x(), overlap.y());
    QVERIFY2(near(upper, blue), mismatch("inside S1", upper, blue));
}

void TestTerrainDrape::rasterInUtmDrapesInPlace()
{
    Harness h;
    QVERIFY(h.open());
    // The raster's center, north-east of the nodes, in EPSG:25832.
    double ux = 1161200.0;
    double uy = 7430100.0;
    QVERIFY(transformPoint(3857, 25832, ux, uy));
    const QColor ground(0, 160, 0);
    const QColor mark(200, 0, 200);
    const QString path =
        writeRgbRaster(QStringLiteral("rgb_25832.tif"), ux, uy, 40, 2.5, ground, mark);
    QVERIFY2(!path.isEmpty(), "the GeoTIFF");
    auto *raster = new GISRasterLayer(path, h.ws);
    h.canvas->addLayer(raster, false);
    const auto at = [&](double eastMeters) {
        double x = ux + eastMeters;
        double y = uy;
        return transformPoint(25832, 3857, x, y) ? pixelAt(*h.globe, x, y) : QColor();
    };

    const QColor center = at(0.0);
    QVERIFY2(near(center, mark), mismatch("the marked block", center, mark));
    const QColor beside = at(30.0);
    QVERIFY2(near(beside, ground), mismatch("the ground", beside, ground));
    const QColor outside = at(80.0);
    QVERIFY2(outside.isValid() && !near(outside, ground) && !near(outside, mark),
             qPrintable(QStringLiteral("outside the raster: ") + describe(outside)));
    raster->setVisible(false);
    const QColor hidden = at(0.0);
    QVERIFY2(near(hidden, outside), mismatch("raster hidden", hidden, outside));
}

void TestTerrainDrape::aMercatorWmtsLayerIsFetchedInTheGlobe()
{
    // I1 (owner 2026-12-11): a WMTS layer on a Web Mercator tile matrix set reaches the globe as
    // its own GetTile URLs, the matrix named by the service's identifier of the tile's zoom; the
    // active layer is followed; hidden, it leaves.
    Harness h;
    QVERIFY(h.open());
    const QColor ortho(200, 30, 30);
    const QColor roads(30, 30, 200);
    OgcServer server([&](const QUrlQuery &q) -> QImage {
        if (q.queryItemValue(QStringLiteral("REQUEST")) != QLatin1String("GetTile") ||
            q.queryItemValue(QStringLiteral("TILEMATRIXSET")) !=
                QLatin1String("GoogleMapsCompatible"))
            return {};
        const QString layer = q.queryItemValue(QStringLiteral("LAYER"));
        return layer == QLatin1String("ortho")   ? solidImage(ortho)
               : layer == QLatin1String("roads") ? solidImage(roads)
                                                 : QImage();
    });
    QVERIFY(server.isListening());
    WMTSLayer *wmts = wmtsLayer(
        server, wmtsService({QStringLiteral("ortho"), QStringLiteral("roads")}, mercatorSet()),
        QStringLiteral("ortho"), QStringLiteral("GoogleMapsCompatible"), h.ws);
    h.canvas->addLayer(wmts, false);

    const double x = (kS1West + kS1East) / 2.0;
    const double y = (kS1South + kS1North) / 2.0;
    const QColor shown = pixelAt(*h.globe, x, y);
    QVERIFY2(near(shown, ortho), mismatch("the ortho layer's tile", shown, ortho));
    const auto at = tilePixelOf(*h.globe->frame(), x, y);
    QVERIFY(at.has_value());
    const auto request =
        server.globeQueryWith({{QStringLiteral("LAYER"), QStringLiteral("ortho")},
                               {QStringLiteral("TILEMATRIX"), QStringLiteral("L%1").arg(kZoom)},
                               {QStringLiteral("TILECOL"), QString::number(at->tile.x)},
                               {QStringLiteral("TILEROW"), QString::number(at->tile.y)}});
    QVERIFY2(request.has_value(),
             "no GetTile from the globe for the tile under the point:\n" + server.describeHits());
    QCOMPARE(request->queryItemValue(QStringLiteral("SERVICE")), QStringLiteral("WMTS"));
    QCOMPARE(request->queryItemValue(QStringLiteral("REQUEST")), QStringLiteral("GetTile"));
    QCOMPARE(request->queryItemValue(QStringLiteral("VERSION")), QStringLiteral("1.0.0"));
    QCOMPARE(request->queryItemValue(QStringLiteral("STYLE")), QStringLiteral("default"));
    QCOMPARE(request->queryItemValue(QStringLiteral("TILEMATRIXSET")),
             QStringLiteral("GoogleMapsCompatible"));
    QCOMPARE(request->queryItemValue(QStringLiteral("FORMAT"), QUrl::FullyDecoded),
             QStringLiteral("image/png"));

    wmts->setActiveLayerId(QStringLiteral("roads"));
    const QColor switched = pixelAt(*h.globe, x, y);
    QVERIFY2(near(switched, roads), mismatch("the roads layer's tile", switched, roads));
    wmts->setVisible(false);
    const QColor hidden = pixelAt(*h.globe, x, y);
    QVERIFY2(hidden.isValid() && !near(hidden, roads) && !near(hidden, ortho),
             qPrintable(QStringLiteral("hidden: ") + describe(hidden)));
}

void TestTerrainDrape::aUtmWmtsLayerIsDrawnInPlace()
{
    // I1: a WMTS set in another CRS (EPSG:25832) is drawn: the globe's worker fetches the tiles
    // that cover the globe tile at the level whose pixel matches the tile's texel and resamples
    // them through the CRS, so a mark lands where the service put it.
    Harness h;
    QVERIFY(h.open());
    double ux = 1161200.0;
    double uy = 7430100.0;
    QVERIFY(transformPoint(3857, 25832, ux, uy));
    const QColor ground(0, 160, 0);
    const QColor mark(200, 0, 200);
    OgcServer server([&](const QUrlQuery &q) -> QImage {
        if (q.queryItemValue(QStringLiteral("LAYER")) != QLatin1String("ortho") ||
            q.queryItemValue(QStringLiteral("TILEMATRIXSET")) != QLatin1String("View1"))
            return {};
        return paintTile(q, kUtmTopResolution, kUtmLeft, kUtmTop, [&](double x, double y) {
            return std::abs(x - ux) <= 10.0 && std::abs(y - uy) <= 10.0 ? mark : ground;
        });
    });
    QVERIFY(server.isListening());
    WMTSLayer *wmts = wmtsLayer(server, wmtsService({QStringLiteral("ortho")}, utmSet()),
                                QStringLiteral("ortho"), QStringLiteral("View1"), h.ws);
    h.canvas->addLayer(wmts, false);
    const auto at = [&](double eastMeters) {
        double x = ux + eastMeters;
        double y = uy;
        return transformPoint(25832, 3857, x, y) ? pixelAt(*h.globe, x, y) : QColor();
    };

    const QColor center = at(0.0);
    QVERIFY2(near(center, mark), mismatch("the marked block", center, mark));
    const QColor beside = at(30.0);
    QVERIFY2(near(beside, ground), mismatch("the ground", beside, ground));
    // A zoom-17 tile's texel at 55.5 N is 0.68 m: the 0.8 m level (L11) holds the mark's tile,
    // neither a coarser nor a finer one.
    const double tileMeters = kTileSize * kUtmTopResolution / double(1 << 11);
    const int col = int(std::floor((ux - kUtmLeft) / tileMeters));
    const int row = int(std::floor((kUtmTop - uy) / tileMeters));
    QVERIFY2(server
                 .globeQueryWith({{QStringLiteral("TILEMATRIX"), QStringLiteral("L11")},
                                  {QStringLiteral("TILECOL"), QString::number(col)},
                                  {QStringLiteral("TILEROW"), QString::number(row)}})
                 .has_value(),
             "no GetTile from the globe at L11 for the mark's tile:\n" + server.describeHits());
    for (const OgcServer::Hit &hit : server.hits) {
        if (hit.userAgent != QLatin1String(BasemapTileSource::kUserAgent))
            continue;
        QVERIFY2(hit.query.queryItemValue(QStringLiteral("TILEMATRIX")) == QLatin1String("L11"),
                 qPrintable(hit.query.toString(QUrl::FullyDecoded)));
    }
    wmts->setVisible(false);
    const QColor hidden = at(0.0);
    QVERIFY2(hidden.isValid() && !near(hidden, mark) && !near(hidden, ground),
             qPrintable(QStringLiteral("hidden: ") + describe(hidden)));
}

void TestTerrainDrape::aWebMercatorSetOffThePyramidIsDrawn()
{
    // I1: a Web Mercator set with its own origin is not the globe's pyramid: it is drawn like any
    // other set, from its tiles at the level whose pixel matches the tile's texel (1.19 m of
    // EPSG:3857 at zoom 17: the 1.6 m level, L10), not asked for as the globe's own tiles.
    Harness h;
    QVERIFY(h.open());
    const double ux = 1161200.0;
    const double uy = 7430100.0;
    const QColor ground(0, 160, 0);
    const QColor mark(200, 0, 200);
    OgcServer server([&](const QUrlQuery &q) -> QImage {
        if (q.queryItemValue(QStringLiteral("LAYER")) != QLatin1String("ortho") ||
            q.queryItemValue(QStringLiteral("TILEMATRIXSET")) != QLatin1String("DenmarkBox"))
            return {};
        return paintTile(q, kUtmTopResolution, kBoxLeft, kBoxTop, [&](double x, double y) {
            return std::abs(x - ux) <= 10.0 && std::abs(y - uy) <= 10.0 ? mark : ground;
        });
    });
    QVERIFY(server.isListening());
    WMTSLayer *wmts = wmtsLayer(server, wmtsService({QStringLiteral("ortho")}, mercatorBoxSet()),
                                QStringLiteral("ortho"), QStringLiteral("DenmarkBox"), h.ws);
    h.canvas->addLayer(wmts, false);

    const QColor center = pixelAt(*h.globe, ux, uy);
    QVERIFY2(near(center, mark), mismatch("the marked block", center, mark));
    const QColor beside = pixelAt(*h.globe, ux + 30.0, uy);
    QVERIFY2(near(beside, ground), mismatch("the ground", beside, ground));
    const double tileMeters = kTileSize * kUtmTopResolution / double(1 << 10);
    const int col = int(std::floor((ux - kBoxLeft) / tileMeters));
    const int row = int(std::floor((kBoxTop - uy) / tileMeters));
    QVERIFY2(server
                 .globeQueryWith({{QStringLiteral("TILEMATRIX"), QStringLiteral("L10")},
                                  {QStringLiteral("TILECOL"), QString::number(col)},
                                  {QStringLiteral("TILEROW"), QString::number(row)}})
                 .has_value(),
             "no GetTile from the globe at L10 for the mark's tile:\n" + server.describeHits());
    for (const OgcServer::Hit &hit : server.hits) {
        if (hit.userAgent != QLatin1String(BasemapTileSource::kUserAgent))
            continue;
        QVERIFY2(hit.query.queryItemValue(QStringLiteral("TILEMATRIX")) == QLatin1String("L10"),
                 qPrintable(hit.query.toString(QUrl::FullyDecoded)));
    }
}

void TestTerrainDrape::aWmsLayerIsDrawnInTheGlobe()
{
    // I1: a WMS layer is drawn one GetMap a globe tile: in EPSG:3857 when the service has it (the
    // tile's own extent, 256 x 256), else in EPSG:4326 with the rows moved from latitude to
    // Mercator; the active layer is followed; hidden, it leaves.
    Harness h;
    QVERIFY(h.open());
    const double x = (kS1West + kS1East) / 2.0;
    const double y = (kS1South + kS1North) / 2.0;
    double lon0 = 0.0;
    double lat0 = 0.0;
    QVERIFY(h.globe->frame()->canvasToGeodetic(x, y, lon0, lat0));
    const QColor ground(0, 160, 0);
    const QColor mark(200, 0, 200);
    const QColor roads(230, 200, 0);
    OgcServer server([&](const QUrlQuery &q) -> QImage {
        const auto grid = GetMapGrid::of(q);
        if (!grid || q.queryItemValue(QStringLiteral("REQUEST")) != QLatin1String("GetMap"))
            return {};
        const QString layers = q.queryItemValue(QStringLiteral("LAYERS"));
        if (layers == QLatin1String("roads"))
            return solidImage(roads, grid->width, grid->height);
        if (layers != QLatin1String("aerial"))
            return {};
        // The mark: a 20 m block about the point, and everything north of 80 N.
        QImage image(grid->width, grid->height, QImage::Format_ARGB32);
        for (int j = 0; j < grid->height; ++j) {
            for (int i = 0; i < grid->width; ++i) {
                double lon = 0.0;
                double lat = 0.0;
                grid->lonLatAt(i, j, lon, lat);
                const bool marked =
                    (std::abs(lon - lon0) <= 0.00016 && std::abs(lat - lat0) <= 0.00009) ||
                    lat >= 80.0;
                image.setPixelColor(i, j, marked ? mark : ground);
            }
        }
        return image;
    });
    QVERIFY(server.isListening());

    auto *wms = new WMSLayer(QUrl(server.url()), h.ws);
    wms->setServiceInfo(wmsService({QStringLiteral("EPSG:4326"), QStringLiteral("EPSG:3857")}));
    wms->setActiveLayerName(QStringLiteral("aerial"));
    h.canvas->addLayer(wms, false);
    const QColor center = pixelAt(*h.globe, x, y);
    QVERIFY2(near(center, mark), mismatch("the marked block", center, mark));
    const QColor beside = pixelAt(*h.globe, x + 30.0, y);
    QVERIFY2(near(beside, ground), mismatch("the ground", beside, ground));
    const auto at = tilePixelOf(*h.globe->frame(), x, y);
    QVERIFY(at.has_value());
    const auto request =
        server.globeQueryWith({{QStringLiteral("CRS"), QStringLiteral("EPSG:3857")},
                               {QStringLiteral("LAYERS"), QStringLiteral("aerial")},
                               {QStringLiteral("WIDTH"), QStringLiteral("256")},
                               {QStringLiteral("HEIGHT"), QStringLiteral("256")}});
    QVERIFY2(request.has_value(),
             "no GetMap from the globe in EPSG:3857 at 256 x 256:\n" + server.describeHits());
    const auto grid = GetMapGrid::of(*request);
    QVERIFY(grid.has_value());
    const TileBounds b = TilePyramid::bounds(at->tile);
    const double a = GeoFrame::kSemiMajor;
    QVERIFY2(std::abs(grid->x0 - b.west * kDegree * a) < 0.01 &&
                 std::abs(grid->x1 - b.east * kDegree * a) < 0.01 &&
                 std::abs(grid->y0 - std::asinh(std::tan(b.south * kDegree)) * a) < 0.01 &&
                 std::abs(grid->y1 - std::asinh(std::tan(b.north * kDegree)) * a) < 0.01,
             qPrintable(QStringLiteral("BBOX %1 is not the tile's")
                            .arg(request->queryItemValue(QStringLiteral("BBOX")))));
    wms->setActiveLayerName(QStringLiteral("roads"));
    const QColor switched = pixelAt(*h.globe, x, y);
    QVERIFY2(near(switched, roads), mismatch("the roads layer", switched, roads));
    wms->setVisible(false);
    const QColor hidden = pixelAt(*h.globe, x, y);
    QVERIFY2(hidden.isValid() && !near(hidden, roads) && !near(hidden, mark),
             qPrintable(QStringLiteral("hidden: ") + describe(hidden)));

    // A service without Web Mercator: EPSG:4326 is asked and the rows are moved to Mercator.
    auto *geographic = new WMSLayer(QUrl(server.url()), h.ws);
    geographic->setServiceInfo(wmsService({QStringLiteral("EPSG:4326")}));
    geographic->setActiveLayerName(QStringLiteral("aerial"));
    h.canvas->addLayer(geographic, false);
    const QColor placed = pixelAt(*h.globe, x, y);
    QVERIFY2(near(placed, mark), mismatch("the marked block through EPSG:4326", placed, mark));
    QVERIFY2(server
                 .globeQueryWith({{QStringLiteral("CRS"), QStringLiteral("EPSG:4326")},
                                  {QStringLiteral("LAYERS"), QStringLiteral("aerial")}})
                 .has_value(),
             "no GetMap from the globe in EPSG:4326:\n" + server.describeHits());
    // Tile (2, 2, 0) spans 66.5 to 85.05 N: 80 N is row 114 in Mercator, row 70 in latitude.
    const QColor high = composedPixel(*h.globe, TilePixel{TileId{2, 2, 0}, QPoint(128, 90)});
    QVERIFY2(near(high, mark), mismatch("81 N, north of the 80 N edge", high, mark));
    const QColor low = composedPixel(*h.globe, TilePixel{TileId{2, 2, 0}, QPoint(128, 140)});
    QVERIFY2(near(low, ground), mismatch("78 N, south of the 80 N edge", low, ground));
}

QTEST_MAIN(TestTerrainDrape)
#include "test_terrain_drape.moc"
