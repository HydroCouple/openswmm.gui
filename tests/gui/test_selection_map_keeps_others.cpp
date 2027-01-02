/*! \file test_selection_map_keeps_others.cpp
 *  \brief A selection change on the map keeps curves, time series and mesh cells selected.
 *
 *  The model layer owns nodes, links, subcatchments and rain gages. The project window's
 *  bridge used to replace the whole selection bus with the layer's objects on every
 *  layer-side change (a click, a rubber band, an undo, the model rebuilt after an edit), so
 *  a curve, time series or mesh cell selected in another panel was dropped. The owner chose
 *  (2026-12-24) that a map-side change replaces only the objects the map owns.
 */
#include "layers/swmmmodellayer.h"
#include "mesh/meshobjectref.h"
#include "project/openswmmvisworkspace.h"
#include "selection/selectionmanager.h"
#include "swmmvisprojectwindow.h"

#include <QDir>
#include <QTest>

namespace
{

QString fixturePath()
{
    return QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")))
        .filePath(QStringLiteral("typed_selection_fixture.inp"));
}

} // namespace

class TestSelectionMapKeepsOthers : public QObject
{
    Q_OBJECT
    OpenSWMMVisWorkspace *ws = nullptr;
    SWMMVisProjectWindow *window = nullptr;

private slots:
    void initTestCase()
    {
        ws = OpenSWMMVisWorkspace::newInstance(QString(), nullptr);
        window = new SWMMVisProjectWindow(ws, fixturePath(), nullptr);
        QList<QString> warnings, errors;
        QVERIFY(window->loadModel(warnings, errors));
        QVERIFY(window->modelLayer());
    }

    void cleanupTestCase()
    {
        delete window;
        delete ws;
    }

    /** @brief A map pick replaces the selected node and keeps the curve, series and cell. */
    void mapPickKeepsCurvesSeriesAndMeshCells()
    {
        SelectionManager *bus = window->selectionManager();
        const SWMMObjectRef j1{SWMMObjectRef::Node, QStringLiteral("J1")};
        const SWMMObjectRef o1{SWMMObjectRef::Node, QStringLiteral("O1")};
        const SWMMObjectRef curve{SWMMObjectRef::Curve, QStringLiteral("CURVE1")};
        const SWMMObjectRef series{SWMMObjectRef::TimeSeries, QStringLiteral("TS1")};
        const SWMMObjectRef cell = mesh::MeshObjectRef::cell(QStringLiteral("mesh.2dm"), 3);
        bus->select(QSet<SWMMObjectRef>{j1, curve, series, cell}, SelectionManager::Replace);
        QVERIFY(bus->selection().contains(j1));

        // A click on O1 on the map: the layer's own selection changes.
        window->modelLayer()->setSelectedElements({{QStringLiteral("O1"), SWMMModelLayer::kKindNode}});

        const QSet<SWMMObjectRef> now = bus->selection();
        QVERIFY(now.contains(o1));
        QVERIFY(!now.contains(j1));
        QVERIFY2(now.contains(curve), "the selected curve was dropped");
        QVERIFY2(now.contains(series), "the selected time series was dropped");
        QVERIFY2(now.contains(cell), "the selected mesh cell was dropped");

        // Clearing the map's selection leaves the others too.
        window->modelLayer()->setSelectedElements({});
        QCOMPARE(bus->selection(), (QSet<SWMMObjectRef>{curve, series, cell}));
    }
};

QTEST_MAIN(TestSelectionMapKeepsOthers)
#include "test_selection_map_keeps_others.moc"
