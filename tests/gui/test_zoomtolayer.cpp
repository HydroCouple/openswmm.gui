/**
 * @file      test_zoomtolayer.cpp
 * @brief     Zoom to Layer on the 2D mesh, the 1D output and the 2D output of a project.
 * @date      2026
 * @license   GPL-3.0-or-later
 */
#include "layers/swmm2dmeshlayer.h"
#include "layers/swmm2dresultslayer.h"
#include "layers/swmmmodellayer.h"
#include "layers/swmmresultslayer.h"
#include "map/mapcanvas.h"
#include "map/spatialreferencesystem.h"
#include "project/openswmmvisworkspace.h"
#include "swmmvisprojectwindow.h"
#include "ui/panels/layertreepanel.h"

#include <QSignalSpy>
#include <QSortFilterProxyModel>
#include <QTest>
#include <QTreeView>

namespace
{
constexpr double kX = 955000.0, kY = 1838000.0, kSide = 500.0; // metres: no longitude or latitude

/*! \brief One square of two dry cells at (kX, kY). */
class SquareSource : public IMesh2DSource
{
public:
    int vertexCount() const override { return 4; }
    int triangleCount() const override { return 2; }
    int timeCount() const override { return 1; }
    bool readMeshGeometry(std::vector<double> &x, std::vector<double> &y, std::vector<double> &z,
                          std::vector<std::array<int, 3>> &tris) override
    {
        x = {kX, kX + kSide, kX + kSide, kX};
        y = {kY, kY, kY + kSide, kY + kSide};
        z = {0, 0, 0, 0};
        tris = {{0, 1, 2}, {0, 2, 3}};
        return true;
    }
    bool readDepthsAt(int, std::vector<float> &d) override
    {
        d = {0, 0};
        return true;
    }
};

mesh::MeshResult square()
{
    mesh::MeshResult m;
    for (auto p : {QPointF(kX, kY), QPointF(kX + kSide, kY), QPointF(kX + kSide, kY + kSide),
                   QPointF(kX, kY + kSide)})
        m.vertices.append({p, 0});
    m.triangles = {{0, 1, 2}, {0, 2, 3}};
    return m;
}
} // namespace

class TestZoomToLayer : public QObject
{
    Q_OBJECT

    std::unique_ptr<OpenSWMMVisWorkspace> m_workspace;
    std::unique_ptr<SWMMVisProjectWindow> m_window;
    std::unique_ptr<LayerTreePanel> m_panel;
    SWMM2DMeshLayer *m_mesh = nullptr;
    SWMM2DResultsLayer *m_water = nullptr;
    SWMMResultsLayer *m_output = nullptr;

    MapCanvas *canvas() const { return m_window->canvas(); }

    void setModelCrs(int epsg)
    {
        auto *model = m_window->modelLayer();
        model->setSRS(SpatialReferenceSystem::fromAuthCode(QStringLiteral("EPSG"), epsg, model),
                      true);
    }

    /*! \brief Selects \p layer's row and zooms to it from a far view, as the row's menu does. */
    void zoom(OpenSWMMVisLayer *layer)
    {
        canvas()->setExtent(MapExtent(-9e6, -9e6, -8.9e6, -8.9e6), false);
        auto *tree = m_panel->findChild<QTreeView *>();
        auto *proxy = qobject_cast<QSortFilterProxyModel *>(tree->model());
        tree->setCurrentIndex(proxy->mapFromSource(m_panel->model()->indexForLayer(layer)));
        QVERIFY(QMetaObject::invokeMethod(m_panel.get(), "onZoomToSelectedLayer",
                                          Qt::DirectConnection));
    }

    bool shows(double x, double y, double widest) const
    {
        const MapExtent view = canvas()->extent();
        return view.contains(x, y) && view.width() < widest;
    }

    /*! \brief Adds the three layers as the app does: in the model's CRS at that moment. */
    void addLayers()
    {
        auto *model = m_window->modelLayer();
        m_mesh = new SWMM2DMeshLayer(square(), QStringLiteral("square.2dm"));
        m_mesh->setSRS(new SpatialReferenceSystem(*model->srs(), m_mesh), true);
        canvas()->addLayer(m_mesh, false);
        m_output = new SWMMResultsLayer(QStringLiteral("missing.out"), model);
        canvas()->addLayer(m_output, false);
        m_water = new SWMM2DResultsLayer;
        m_water->setAsyncSurface(false);
        m_water->setFallbackCoordinateScale(1.0);
        m_water->setSource(std::make_unique<SquareSource>());
        m_water->setSRS(new SpatialReferenceSystem(*model->srs(), m_water), true);
        canvas()->addLayer(m_water, false);
    }

private slots:
    void init()
    {
        const QString inp = QFINDTESTDATA("data/typed_selection_fixture.inp");
        QVERIFY(!inp.isEmpty());
        m_workspace.reset(OpenSWMMVisWorkspace::newInstance({}, nullptr));
        m_window = std::make_unique<SWMMVisProjectWindow>(m_workspace.get(), inp, nullptr);
        QList<QString> warnings, errors;
        QVERIFY2(m_window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char(';'))));
        canvas()->resize(800, 600);
        m_panel = std::make_unique<LayerTreePanel>(canvas());
    }

    void cleanup()
    {
        m_panel.reset();
        m_window.reset();
        m_workspace.reset();
    }

    /** @brief Each layer's row zooms the map to it. */
    void eachLayerIsFramed()
    {
        addLayers();
        zoom(m_mesh);
        QVERIFY(shows(kX + kSide / 2, kY + kSide / 2, 4 * kSide));
        zoom(m_water);
        QVERIFY(shows(kX + kSide / 2, kY + kSide / 2, 4 * kSide));
        // The 1D output draws the model's objects: the fixture's nodes are at x 0 to 2000.
        QCOMPARE(m_output->extent(), m_window->modelLayer()->extent());
        zoom(m_output);
        const MapExtent model = canvas()->layerExtentInCanvasCRS(m_window->modelLayer());
        QVERIFY(shows(model.centerX(), model.centerY(), 4 * std::max(model.width(), model.height())));
    }

    /** @brief A model taken for longitude and latitude: the zoom says why it stays, and works once
     *  the right CRS is assigned. */
    void assigningTheCrsRepairsTheZoom()
    {
        setModelCrs(4326);
        addLayers();
        QSignalSpy failed(m_panel.get(), &LayerTreePanel::zoomToLayerFailed);
        zoom(m_mesh);
        QCOMPARE(failed.count(), 1);
        QVERIFY(failed.first().first().toString().contains(QStringLiteral("4326")));

        const std::unique_ptr<SpatialReferenceSystem> lambert(
            SpatialReferenceSystem::fromAuthCode(QStringLiteral("EPSG"), 27563));
        QVERIFY(lambert);
        QString error;
        QVERIFY2(m_window->assignProjectCrs(*lambert, &error), qPrintable(error));
        for (OpenSWMMVisLayer *layer : QList<OpenSWMMVisLayer *>{m_mesh, m_water, m_output})
            QVERIFY2(layer->srs() && layer->srs()->equals(*lambert), qPrintable(layer->name()));
        zoom(m_mesh);
        QVERIFY(shows(kX + kSide / 2, kY + kSide / 2, 4 * kSide));
        zoom(m_water);
        QVERIFY(shows(kX + kSide / 2, kY + kSide / 2, 4 * kSide));
        QCOMPARE(failed.count(), 1);
    }

    /** @brief A mesh in a CRS of its own keeps it, and so does every mesh when the model's
     *  coordinates are reprojected, which leaves the mesh's as they are. */
    void aMeshNotInTheNewCrsKeepsItsOwn()
    {
        setModelCrs(27563);
        addLayers();
        m_window->adoptReprojectedCrs(*std::unique_ptr<SpatialReferenceSystem>(
            SpatialReferenceSystem::fromAuthCode(QStringLiteral("EPSG"), 2154)));
        QCOMPARE(m_window->modelLayer()->srs()->toAuthority(), QStringLiteral("EPSG:2154"));
        QCOMPARE(m_output->srs()->toAuthority(), QStringLiteral("EPSG:2154"));
        QCOMPARE(m_mesh->srs()->toAuthority(), QStringLiteral("EPSG:27563"));
        QCOMPARE(m_water->srs()->toAuthority(), QStringLiteral("EPSG:27563"));
        setModelCrs(3857);
        QCOMPARE(m_mesh->srs()->toAuthority(), QStringLiteral("EPSG:27563"));
    }
};

QTEST_MAIN(TestZoomToLayer)
#include "test_zoomtolayer.moc"
