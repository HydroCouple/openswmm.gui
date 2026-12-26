/**
 * @file      test_roofdelivery.cpp
 * @brief     Subcatchments that deliver to 2D mesh cells (ROOF_SUBCATCHMENT_GUI_PLAN_2026-12-24):
 *            the delivery dialog, the Outlet picker, the attribute table, the map, the checks before
 *            a save, and roofs made from a building layer. The models it saves stay in
 *            tests/gui/data/roof_delivery_output for review.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "project/openswmmvisworkspace.h"
#include "layers/gisvectorlayer.h"
#include "layers/roofdelivery.h"
#include "layers/swmm2dmeshlayer.h"
#include "layers/swmmmodellayer.h"
#include "map/mapcanvas.h"
#include "map/spatialreferencesystem.h"
#include "map/swmm2dmeshqsgrenderer.h"
#include "mesh/inpmeshreader.h"
#include "render/sublayers/coupledcellsublayer.h"
#include "swmmvisprojectwindow.h"
#include "ui/dialogs/roofdeliverydialog.h"
#include "ui/dialogs/rooffootprintsdialog.h"
#include "ui/panels/swmmattributetablemodel.h"
#include "ui/properties/dataobjectpickereditor.h"

#include <openswmm/engine/openswmm_2d.h>
#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_model.h>
#include <openswmm/engine/openswmm_pollutants.h>
#include <openswmm/engine/openswmm_subcatchments.h>

#include <QComboBox>
#include <QElapsedTimer>
#include <QRadioButton>
#include <QSGFlatColorMaterial>
#include <QSGGeometryNode>
#include <QTableWidget>
#include <QUndoStack>
#include <QtTest>

#include <memory>

using openswmmvis::ui::RoofDeliveryDialog;
using openswmmvis::ui::RoofFootprintsDialog;
namespace roof = openswmmvis::roof;

class TestRoofDelivery : public QObject
{
    Q_OBJECT

    std::unique_ptr<OpenSWMMVisWorkspace> workspace;
    std::unique_ptr<SWMMVisProjectWindow> window;
    SWMM2DMeshLayer *mesh = nullptr;

    static QString data(const QString &name)
    {
        return QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", ".")).filePath(name);
    }
    static QString output(const QString &name)
    {
        QDir().mkpath(data("roof_delivery_output"));
        return data("roof_delivery_output/" + name);
    }
    SWMMModelLayer *model() const { return window->modelLayer(); }
    SWMM_Engine engine() const { return model()->engine(); }
    int index(const char *name) const { return swmm_subcatch_index(engine(), name); }
    DataObjectRef outlet(const char *name) const
    {
        return roof::readOutlet(engine(), model(), index(name));
    }

    /// Open @p path in a project window with its mesh layer.
    bool open(const QString &path)
    {
        window.reset();
        mesh = nullptr;
        window = std::make_unique<SWMMVisProjectWindow>(workspace.get(), path, nullptr);
        QList<QString> warnings, errors;
        if (!window->loadModel(warnings, errors)) {
            qWarning() << errors;
            return false;
        }
        auto read = mesh::InpMeshReader::read(path);
        if (!read.hasMesh)
            return false;
        mesh = new SWMM2DMeshLayer(read.mesh, path);
        mesh->setActiveMesh(true);
        window->canvas()->addLayer(mesh);
        window->attachMeshLayer(mesh, /*pristine=*/true);
        window->canvas()->undoStack()->clear(); // the two "Add Layer" steps
        return true;
    }

private slots:
    void initTestCase()
    {
        workspace.reset(OpenSWMMVisWorkspace::newInstance(QString(), nullptr));
    }
    void init()
    {
        const QString deck = output("work.inp");
        QFile::remove(deck);
        QVERIFY(QFile::copy(data("roof_delivery/building_hole.inp"), deck));
        QVERIFY(open(deck));
    }
    void cleanupTestCase() { window.reset(); }

    /** Automatic delivery through the dialog: one undo step, ready and refused roofs, the map. */
    void automaticDeliveryAppliesUndoesAndDraws()
    {
        const auto before = outlet("R1");
        QCOMPARE(before.outletTarget, DataObjectRef::NodeOutlet);
        RoofDeliveryDialog dialog(model(), mesh, window->selectionManager(), {"R1", "R2", "R3"});
        // R2 is meshed over and R3 has no outline.
        QCOMPARE(dialog.readyNames(), QStringList{"R1"});
        auto *table = dialog.findChild<QTableWidget *>("roofTable");
        QVERIFY(table->item(0, 2)->text().startsWith("4 cells, 40.0"));
        QVERIFY(table->item(1, 3)->text().contains("No mesh hole"));
        QVERIFY(table->item(2, 3)->text().contains("no outline"));
        QVERIFY(!dialog.findChild<QRadioButton *>("roofChosen")->isEnabled());
        dialog.show();
        dialog.grab().save(output("dialog_automatic.png"));

        QString error;
        QVERIFY2(dialog.apply(&error), qPrintable(error));
        QCOMPARE(outlet("R1").outletTarget, DataObjectRef::CellsOutlet);
        QVERIFY(outlet("R1").outletCells.isEmpty());
        QCOMPARE(outlet("R2").outletTarget, DataObjectRef::NodeOutlet);
        QCOMPARE(window->canvas()->undoStack()->count(), 1);

        // The Roof Cells row, the cell table's names and the outlet lines follow.
        QCOMPARE(mesh->roofsByCell().size(), 4);
        for (const auto &roofs : mesh->roofsByCell())
            QCOMPARE(roofs, QStringList{"R1"});
        QCOMPARE(mesh->highlightedCells(mesh->roofCellSublayer()).size(), 4);
        QVERIFY(mesh->highlightedCells(mesh->coupledCellSublayer()).isEmpty());

        // On the map: 4 filled triangles while the row shows, none when it is hidden or empty.
        class Renderer : public SWMM2DMeshQSGRenderer
        {
        public:
            QSGNode *sync(QSGNode *node = nullptr) { return updatePaintNode(node, nullptr); }
        } renderer;
        renderer.setWidth(300);
        renderer.setHeight(300);
        renderer.setMapExtent(MapExtent(0, 0, 30, 30));
        renderer.setLayer(mesh);
        const QColor fill(10, 200, 60, 90);
        mesh->roofCellSublayer()->coupledStyle()->setFillColor(fill);
        std::unique_ptr<QSGNode> root(renderer.sync());
        const auto drawn = [&] {
            root.reset(renderer.sync(root.release()));
            int count = 0;
            for (auto *node = root->firstChild(); node; node = node->nextSibling())
                if (node->type() == QSGNode::GeometryNodeType) {
                    auto *g = static_cast<QSGGeometryNode *>(node);
                    auto *m = dynamic_cast<QSGFlatColorMaterial *>(g->material());
                    if (m && m->color() == fill)
                        count += g->geometry()->vertexCount();
                }
            return count;
        };
        QCOMPARE(drawn(), 12);
        mesh->roofCellSublayer()->setVisible(false);
        QCOMPARE(drawn(), 0);
        mesh->roofCellSublayer()->setVisible(true);
        QCOMPARE(drawn(), 12);

        window->canvas()->undoStack()->undo();
        QCOMPARE(outlet("R1"), before);
        QCOMPARE(drawn(), 0);
        QVERIFY(mesh->roofsByCell().isEmpty());
        window->canvas()->undoStack()->redo();
        QCOMPARE(mesh->roofsByCell().size(), 4);
    }

    /** Chosen cells keep their shares through undo, a node outlet and a save. */
    void chosenCellsRoundTrip()
    {
        RoofDeliveryDialog dialog(model(), mesh, window->selectionManager(), {"R2"});
        dialog.setChosenCells({0, 1, 2});
        QVERIFY(dialog.findChild<QRadioButton *>("roofChosen")->isChecked());
        auto *cells = dialog.findChild<QTableWidget *>("roofCells");
        cells->item(0, 1)->setText("0.5");
        QVERIFY(dialog.readyNames().isEmpty()); // 0.5 + 1/3 + 1/3
        cells->item(1, 1)->setText("0.25");
        cells->item(2, 1)->setText("0.25");
        QCOMPARE(dialog.readyNames(), QStringList{"R2"});
        dialog.show();
        dialog.grab().save(output("dialog_chosen.png"));
        QString error;
        QVERIFY2(dialog.apply(&error), qPrintable(error));
        const QVector<QPair<int, double>> want{{0, 0.5}, {1, 0.25}, {2, 0.25}};
        QCOMPARE(outlet("R2").outletCells, want);

        // The table edits it as any outlet; undo brings the rows back.
        SWMMAttributeTableModel table;
        table.setSource(model(), SWMMModelLayer::CatSubcatchments);
        auto node = outlet("R1");
        QVERIFY2(table.applyScalarEdits({"R2"}, {{"Outlet", QVariant::fromValue(node)}},
                                        window->canvas()->undoStack(), &error),
                 qPrintable(error));
        QCOMPARE(outlet("R2").outletTarget, DataObjectRef::NodeOutlet);
        window->canvas()->undoStack()->undo();
        QCOMPARE(outlet("R2").outletCells, want);

        for (const char *ext : {"inp", "gpkg"}) {
            const QString saved = output(QStringLiteral("chosen.") + ext);
            QFile::remove(saved);
            QVERIFY2(window->saveAs(saved, &error), qPrintable(error));
            SWMMModelLayer reopened(saved);
            QList<QString> warnings, errors;
            QVERIFY2(reopened.loadModel(warnings, errors), qPrintable(errors.join('\n')));
            QCOMPARE(roof::readOutlet(reopened.engine(), nullptr,
                                      swmm_subcatch_index(reopened.engine(), "R2"))
                         .outletCells,
                     want);
        }
    }

    /** The Outlet dropdown offers 2D mesh cells, and its button asks for the dialog. */
    void outletPickerOffersCells()
    {
        DataObjectPickerEditor picker;
        picker.setValue(outlet("R1"));
        auto *combo = picker.findChild<QComboBox *>();
        QVERIFY(combo);
        QVERIFY(combo->findText(roof::cellsLabel()) >= 0);
        QSignalSpy asked(model(), &SWMMModelLayer::roofDeliveryRequested);
        picker.applyPickedName(roof::cellsLabel());
        QCOMPARE(picker.value().outletTarget, DataObjectRef::CellsOutlet);
        QVERIFY(picker.value().outletCells.isEmpty());
        picker.applyPickedName("Node: J1");
        QCOMPARE(picker.value().outletTarget, DataObjectRef::NodeOutlet);
        QCOMPARE(picker.value().currentName, QString("J1"));

        window->showRoofDelivery({"R1"});
        auto *dialog = window->findChild<RoofDeliveryDialog *>();
        QVERIFY(dialog);
        QCOMPARE(dialog->readyNames(), QStringList{"R1"});
        dialog->close();
    }

    /** An emptied outlet stays in the editor but is never written to a file (fault B). */
    void emptyOutletBlocksTheSave()
    {
        DataObjectRef none = outlet("R1");
        none.currentName.clear();
        none.outletTarget = DataObjectRef::Automatic;
        QVERIFY(roof::writeOutlet(engine(), index("R1"), none));
        QString error;
        const QString path = output("not_written.inp");
        QFile::remove(path);
        QVERIFY(!window->saveAs(path, &error));
        QVERIFY2(error.contains("R1"), qPrintable(error));
        QVERIFY(!QFile::exists(path));
    }

    /** Clearing or redirecting a roof's outlet leaves a file that opens (faults A and B). */
    void savedRoofReopensAfterEveryOutletEdit()
    {
        const int r1 = index("R1");
        QString error;
        const auto reopens = [&](const QString &name) {
            const QString path = output(name);
            if (!window->saveAs(path, &error))
                return false;
            SWMMModelLayer reopened(path);
            QList<QString> warnings, errors;
            const bool ok = reopened.loadModel(warnings, errors);
            error = errors.join('\n');
            return ok;
        };
        QVERIFY(roof::writeOutlet(engine(), r1, roof::cellsOutlet(engine(), model())));
        QVERIFY2(reopens("roof.inp"), qPrintable(error));
        QCOMPARE(swmm_subcatch_set_outlet(engine(), r1, 0), SWMM_OK);
        QVERIFY2(reopens("roof_to_node.inp"), qPrintable(error));
    }

    /** A new mesh is not saved under chosen cells, which name the old one (fault C). */
    void newMeshRefusesChosenCells_data()
    {
        QTest::addColumn<bool>("external");
        QTest::newRow("inline") << false;
        QTest::newRow("external") << true;
    }
    void newMeshRefusesChosenCells()
    {
        QFETCH(bool, external);
        const QString path = output(external ? "new_mesh_external.inp" : "new_mesh_inline.inp");
        const QString meshPath = output("new_mesh_external.2dm");
        QFile::remove(path);
        QFile::remove(meshPath);
        if (external) {
            mesh->setSourcePath(meshPath);
            mesh->setExternalMesh(true);
        }
        mesh->setOwnsGeneratedTopology(true);
        const int r1 = index("R1");
        QString error;
        QVERIFY(roof::writeOutlet(engine(), r1, roof::cellsOutlet(engine(), model(), {{3, 1.0}})));
        QVERIFY(!window->saveAs(path, &error));
        QVERIFY2(error.contains("[2D_SUBCATCHMENT_CELL_MAP]"), qPrintable(error));
        QVERIFY(!QFile::exists(path) && !QFile::exists(meshPath));

        QVERIFY(roof::writeOutlet(engine(), r1, roof::cellsOutlet(engine(), model())));
        error.clear();
        QVERIFY2(window->saveAs(path, &error), qPrintable(error));
        QVERIFY(open(path));
        QCOMPARE(outlet("R1").outletTarget, DataObjectRef::CellsOutlet);
        QVERIFY(outlet("R1").outletCells.isEmpty());
    }

    /** Roof rows kept in a separate mesh file follow the edits, not the file. */
    void roofRowsInTheMeshFileFollowEdits()
    {
        const QString path = output("rows_in_mesh.inp");
        const QString meshPath = output("rows_in_mesh.2dm");
        QFile::remove(meshPath);
        mesh->setSourcePath(meshPath);
        mesh->setExternalMesh(true);
        mesh->setOwnsGeneratedTopology(true);
        QVERIFY(roof::writeOutlet(engine(), index("R1"), roof::cellsOutlet(engine(), model())));
        QString error;
        QVERIFY2(window->saveAs(path, &error), qPrintable(error));
        // As the engine writes it: the rows stand in the mesh file.
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QByteArray text = file.readAll();
        file.close();
        const int at = text.indexOf("[2D_SUBCATCHMENT_CELL_MAP]");
        QVERIFY(at >= 0);
        int end = text.indexOf("\n[", at);
        end = end < 0 ? text.size() : end + 1;
        text.remove(at, end - at);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write(text);
        file.close();
        QFile meshFile(meshPath);
        QVERIFY(meshFile.open(QIODevice::Append));
        meshFile.write("\n[2D_SUBCATCHMENT_CELL_MAP]\nR1 3\n");
        meshFile.close();

        QVERIFY(open(path));
        QCOMPARE(outlet("R1").outletCells.size(), 1);
        mesh->setSourcePath(meshPath);
        mesh->setExternalMesh(true);
        QVERIFY(roof::writeOutlet(engine(), index("R1"), roof::cellsOutlet(engine(), model())));
        window->setHasChanges(true);
        QVERIFY2(window->saveAs(path, &error), qPrintable(error));
        QVERIFY(open(path));
        QVERIFY2(outlet("R1").outletCells.isEmpty(), "the mesh file brought the old cells back");
    }

    /** Each check of the plan's section 3.5 names its roof. */
    void checksNameTheRoofs()
    {
        const auto text = [&] {
            const auto c = roof::checkOutlets(engine(), &mesh->mesh());
            return QPair<QString, QString>(c.errors.join('\n'), c.warnings.join('\n'));
        };
        const auto cells = roof::cellsOutlet(engine(), model());
        QVERIFY(text().first.isEmpty() && text().second.isEmpty());
        QVERIFY(roof::writeOutlet(engine(), index("R1"), cells));
        QVERIFY(text().first.isEmpty() && text().second.isEmpty());

        QVERIFY(roof::writeOutlet(engine(), index("R2"), cells));
        QVERIFY2(text().second.contains("No mesh hole around: R2"), qPrintable(text().second));
        // R2's own cells: rain on the mesh then counts the roof twice.
        QVERIFY(roof::writeOutlet(engine(), index("R2"),
                                  roof::cellsOutlet(engine(), model(), {{3, 1.0}})));
        QVERIFY2(text().second.contains("twice: R2"), qPrintable(text().second));

        QCOMPARE(swmm_options_set(engine(), "WATER_AGE", "YES"), SWMM_OK);
        QVERIFY2(text().first.contains("Water age"), qPrintable(text().first));
        QCOMPARE(swmm_options_set(engine(), "WATER_AGE", "NO"), SWMM_OK);
        QCOMPARE(swmm_options_set(engine(), "HEAT_TRANSPORT", "YES"), SWMM_OK);
        QVERIFY2(text().first.contains("Heat transport"), qPrintable(text().first));
        QCOMPARE(swmm_options_set(engine(), "HEAT_TRANSPORT", "NO"), SWMM_OK);
        QVERIFY2(text().first.isEmpty(), qPrintable(text().first));
        // No mesh at all.
        mesh::MeshResult empty;
        QVERIFY(roof::checkOutlets(engine(), &empty).errors.isEmpty()); // the engine has one
    }

    /** One roof per building polygon, with its area, gage and automatic delivery; one undo. */
    void roofsFromBuildings()
    {
        auto *buildings = new GISVectorLayer(data("roof_delivery/buildings.geojson"));
        window->canvas()->addLayer(buildings);
        window->canvas()->undoStack()->clear();
        RoofFootprintsDialog dialog(model(), window->canvas());
        auto *layer = dialog.findChild<QComboBox *>("roofLayer");
        QCOMPARE(layer->count(), 1);
        auto *field = dialog.findChild<QComboBox *>("roofNameField");
        QVERIFY(field->findData("name") > 0);
        field->setCurrentIndex(field->findData("name"));
        dialog.show();
        dialog.grab().save(output("dialog_buildings.png"));
        QString error;
        QVERIFY(dialog.create(&error).isEmpty());
        QVERIFY2(error.contains("no coordinate system"), qPrintable(error));
        model()->setSRS(new SpatialReferenceSystem("EPSG", 3857, model()), true);
        const QStringList names = dialog.create(&error);
        // R1 is taken, and "bad name" cannot be a SWMM name.
        QVERIFY2(names == QStringList({"Hall", "R1_2", "Roof1", "Roof2"}),
                 qPrintable(names.join(',') + error));
        QCOMPARE(swmm_subcatch_count(engine()), 7);
        double area = 0;
        QCOMPARE(swmm_subcatch_get_area(engine(), index("Hall"), &area), SWMM_OK);
        QVERIFY(std::abs(area - 60.0 / 10000) < 1e-9); // 64 m2 less its 4 m2 courtyard, in ha
        int gage = -1;
        QCOMPARE(swmm_subcatch_get_gage(engine(), index("Hall"), &gage), SWMM_OK);
        QCOMPARE(gage, 0);
        for (const QString &name : names)
            QCOMPARE(outlet(name.toUtf8().constData()).outletTarget, DataObjectRef::CellsOutlet);
        QCOMPARE(mesh->roofsByCell().size(), 4); // Hall lies in the hole; the others are meshed

        QUndoStack *undo = window->canvas()->undoStack();
        QCOMPARE(undo->count(), 1);
        undo->undo();
        QCOMPARE(swmm_subcatch_count(engine()), 3);
        QCOMPARE(model()->categoryCount(SWMMModelLayer::CatSubcatchments), 3);
        undo->redo();
        QCOMPARE(swmm_subcatch_count(engine()), 7);

        // A US model on a map in meters: the same roof in acres.
        undo->undo();
        QCOMPARE(swmm_options_set(engine(), "FLOW_UNITS", "CFS"), SWMM_OK);
        RoofFootprintsDialog us(model(), window->canvas());
        QCOMPARE(us.create(&error).size(), 4);
        QCOMPARE(swmm_subcatch_get_area(engine(), index("Roof1"), &area), SWMM_OK);
        QVERIFY2(std::abs(area - 60.0 / 4046.8564224) < 1e-9, qPrintable(QString::number(area)));
        QCOMPARE(mesh->roofsByCell().size(), 4);
    }

    /** Times a bulk convert on a deck named in SWMMVIS_ROOF_SCALE_DECK (gen_load_bench.py). */
    void bulkConvertAtScale()
    {
        const QString deck = qEnvironmentVariable("SWMMVIS_ROOF_SCALE_DECK");
        if (deck.isEmpty())
            QSKIP("Set SWMMVIS_ROOF_SCALE_DECK to a roofholes_*_outfall deck.");
        QVERIFY(open(deck));
        QStringList names;
        for (int i = 0; i < swmm_subcatch_count(engine()); ++i)
            names << QString::fromUtf8(swmm_subcatch_id(engine(), i));
        QElapsedTimer timer;
        const auto lap = [&](const char *what) {
            qInfo("%lld roofs, %lld cells: %s %lld ms", qlonglong(names.size()),
                  qlonglong(mesh->triangleCount()), what, timer.restart());
        };
        timer.start();
        RoofDeliveryDialog dialog(model(), mesh, window->selectionManager(), names);
        lap("preview");
        QCOMPARE(dialog.readyNames().size(), names.size());
        QString error;
        timer.restart();
        QVERIFY2(dialog.apply(&error), qPrintable(error));
        lap("apply");
        emit model()->modelEdited();
        lap("one mesh edit");
        QVERIFY(roof::checkOutlets(engine(), &mesh->mesh()).errors.isEmpty());
        lap("check");
        window->canvas()->undoStack()->undo();
        lap("undo");
        QVERIFY(mesh->roofsByCell().isEmpty());
    }
};

QTEST_MAIN(TestRoofDelivery)
#include "test_roofdelivery.moc"
