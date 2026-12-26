/**
 * @file      test_groundwaterpanel.cpp
 * @brief     The Groundwater dock: zones match the engine's rows, and every edit is undoable.
 *
 * Files land under SWMMVIS_GROUNDWATER_PANEL_OUTPUT/<test>.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "groundwaterpanelfixture.h"

#include "map/tools/maptoolpan.h"
#include "scene/globeview.h"
#include "scene/sceneoverlaywidget.h"
#include "ui/dialogs/mesh2daquifermodel.h"
#include "ui/panels/groundwaterfeaturespage.h"

using namespace groundwatertest;

class TestGroundwaterPanel : public QObject
{
    Q_OBJECT
private slots:
    void zonesEqualTheEnginesRows()
    {
        Fixture f;
        QVERIFY(f.open());
        QVector<int> owners(kCells), row(kCells), conflicts(kCells);
        int written = 0;
        QCOMPARE(swmm_infil2d_get_ownership_bulk(f.model.engine(), owners.data(), row.data(),
                                                 conflicts.data(), kCells, &written),
                 SWMM_OK);
        QCOMPARE(written, kCells);
        const auto &map = f.zones();
        QCOMPARE(map.zoneOfCell.size(), kCells);
        for (int c = 0; c < kCells; ++c)
            QVERIFY2(map.zones[map.zoneOfCell[c]].rows.contains(row[c]),
                     qPrintable(QString("cell %1").arg(c)));
        // All cells, SAND, CLAY, EMPTY, and cells 1 and 8 sharing one record.
        QCOMPARE(map.zones.size(), 5);
        QStringList names;
        QVector<int> counts;
        for (const auto &z : map.zones) {
            names << z.name;
            counts << z.cells;
        }
        QCOMPARE(names, QStringList({"All cells", "SAND", "CLAY", "EMPTY", "Cells 1, 8"}));
        QCOMPARE(counts, QVector<int>({5, 3, 2, 0, 2}));
        auto *list = f.panel.findChild<QTreeWidget *>("gwPanelZones");
        QCOMPARE(list->topLevelItemCount(), 5);
        QCOMPARE(list->topLevelItem(1)->text(2), QString("3 cells"));
    }

    void coloringFollowsTheRows()
    {
        Fixture f;
        QVERIFY(f.open());
        auto *combo = f.panel.findChild<QComboBox *>("gwPanelColorBy");
        const auto row = [&] {
            return qobject_cast<OpenSWMM::Render::MeshFillSublayer *>(
                OpenSWMM::Render::ISublayerHost::findSublayer(*f.mesh, "mesh.cell.groundwater"));
        };
        QVERIFY(row());
        QCOMPARE(row()->fillStyle()->colorByAttributeKey(), QByteArray("gw.zone"));
        QCOMPARE(f.mesh->cellAttributeCategoryNames("gw.zone").size(), 5);
        combo->setCurrentIndex(combo->findData(QByteArray("gw.Ks")));
        QVERIFY(row());
        QCOMPARE(row()->fillStyle()->colorByAttributeKey(), QByteArray("gw.Ks"));
        for (int c = 0; c < kCells; ++c)
            QCOMPARE(f.mesh->groundwaterCellValue(c, "gw.Ks"), f.engineKs(c));
        combo->setCurrentIndex(combo->findData(QByteArray()));
        QVERIFY(!row());
        combo->setCurrentIndex(0);
        QVERIFY(row());
        f.panel.close(); // the map gets its own coloring back
        QVERIFY(!row());
        f.panel.show();
        QVERIFY(row());
    }

    /*! The list, the map and the chips of Chemistry give a zone one color. */
    void zoneColors()
    {
        Fixture f;
        QVERIFY(f.open());
        auto *list = f.panel.findChild<QTreeWidget *>("gwPanelZones");
        auto *row = qobject_cast<OpenSWMM::Render::MeshFillSublayer *>(
            OpenSWMM::Render::ISublayerHost::findSublayer(*f.mesh, "mesh.cell.groundwater"));
        QVERIFY(row);
        const QColor expected[] = {QColor(0xB4, 0xC2, 0xCF), QColor(0xF0, 0xBE, 0x5A),
                                   QColor(0x2F, 0x8F, 0x83), QColor(0xA2, 0x8B, 0xD0),
                                   QColor(0xE0, 0x8A, 0x6D)};
        for (int i = 0; i < 5; ++i) {
            QCOMPARE(f.panel.zoneColor(i), expected[i]);
            QCOMPARE(row->fillStyle()->categoryColorForValue(i), expected[i]);
            QCOMPARE(list->topLevelItem(i)->data(0, Qt::UserRole).value<QColor>(), expected[i]);
        }
        // A color the user gave stays, and the list follows it.
        row->fillStyle()->setCategoryColor(1, QColor(Qt::magenta));
        f.panel.refresh();
        QCOMPARE(f.panel.zoneColor(1), QColor(Qt::magenta));
        QCOMPARE(f.panel.zoneColor(2), expected[2]);
    }

    void newZoneCard()
    {
        Fixture f;
        QVERIFY(f.open());
        auto *card = f.panel.findChild<QWidget *>("gwNewZone");
        auto *start = f.panel.findChild<QPushButton *>("gwPanelNewZone");
        auto *name = f.panel.findChild<QLineEdit *>("gwNewZoneName");
        QVERIFY(card && start && name);
        start->click(); // no cells selected: it says what to do first
        QVERIFY(card->isHidden());
        QVERIFY2(f.message().startsWith("Select cells on the map"), qPrintable(f.message()));
        f.select({8, 9});
        QVERIFY(f.message().isEmpty());
        start->click();
        QVERIFY(!card->isHidden());
        QVERIFY(!start->isVisible());
        f.panel.findChild<QPushButton *>("gwNewZoneCancel")->click();
        QVERIFY(card->isHidden());
        start->click();
        name->clear();
        auto *create = f.panel.findChild<QPushButton *>("gwNewZoneCreate");
        create->click();
        QCOMPARE(f.message(), QString("Enter a name for the zone."));
        QCOMPARE(f.zones().zones.size(), 5);
        name->setText("Gravel lens");
        create->click();
        QVERIFY2(card->isHidden(), qPrintable(f.message()));
        QCOMPARE(f.zones().zones[f.panel.currentZone()].name, QString("Gravel_lens"));
        QCOMPARE(f.zones().zones[f.panel.currentZone()].cells, 2);
        QVERIFY(!f.panel.mapHint().isEmpty()); // what was written shows on the map
    }

    /*! A click on a feature's marker opens it; a click beside it reaches the map's tool. */
    void markerOpensItsFeature()
    {
        using openswmmvis::ui::GroundwaterFeaturesPage;
        using Part = GroundwaterPanel::Part;
        Fixture f;
        QVERIFY(f.open());
        f.canvas.resize(600, 450);
        f.canvas.show();
        f.canvas.zoomToFullExtent();
        OpenSWMMVisMapToolPan pan(&f.canvas);
        f.canvas.setActiveTool(&pan);
        f.panel.showPart(Part::Features);
        QVERIFY2(f.panel.features()->addWell(QPointF(25, 15)), qPrintable(f.message()));
        const auto edges = openswmmvis::ui::Mesh2DAquiferBoundaryModel::eligibility(
                               f.model.engine(), {{0, 0}, {0, 1}, {0, 2}, {0, 3}})
                               .eligible;
        QVERIFY(!edges.isEmpty());
        QVERIFY2(f.panel.features()->addBoundaries({edges.first()}), qPrintable(f.message()));
        QCOMPARE(f.panel.features()->marks().size(), 2);
        QCOMPARE(f.panel.features()->boundaryLines().size(), 1);
        f.panel.showPart(Part::Zones);
        const auto mark = f.panel.features()->marks().first();
        QCOMPARE(mark.kind, GroundwaterFeaturesPage::Wells);
        int x = 0, y = 0;
        f.canvas.toPixelCoords(mark.scene.x(), -mark.scene.y(), x, y);
        QTest::mouseClick(&f.canvas, Qt::LeftButton, {}, QPoint(x + 40, y + 40));
        QCOMPARE(f.panel.part(), Part::Zones);
        QTest::mouseClick(&f.canvas, Qt::LeftButton, {}, QPoint(x + 4, y - 4));
        QCOMPARE(f.panel.part(), Part::Features);
        QCOMPARE(f.panel.features()->kind(), GroundwaterFeaturesPage::Wells);
        QCOMPARE(f.panel.features()->currentRow(), mark.row);
        f.panel.setCurrentZone(f.zoneNamed("SAND"));
        for (const auto &[part, file] : {std::pair(Part::Features, "/map_features.png"),
                                         std::pair(Part::Zones, "/map_zones.png")}) {
            f.panel.showPart(part);
            QCoreApplication::processEvents();
            const QPixmap map = f.canvas.grab();
            QVERIFY(map.save(f.dir + file));
            // The cells show the colors of the zone list, not a blend with the terrain.
            f.canvas.toPixelCoords(25, 15, x, y); // the well's cell, beside its marker
            const QColor shown = map.toImage().pixelColor(
                QPoint(x - 30, y + 30) * map.devicePixelRatio());
            QCOMPARE(shown, f.panel.zoneColor(f.zoneNamed("All cells")));
        }
        auto *by = f.panel.findChild<QComboBox *>("gwPanelColorBy");
        by->setCurrentIndex(by->findData(QByteArray("gw.Ks")));
        QCoreApplication::processEvents();
        QVERIFY(f.canvas.grab().save(f.dir + "/map_conductivity.png"));
        f.canvas.setActiveTool(nullptr);
    }

    /*! The map is the 3D scene unless the user chose the 2D canvas: the panel serves both. */
    void marksWorkInThe3DView()
    {
        using openswmmvis::ui::GroundwaterFeaturesPage;
        using Part = GroundwaterPanel::Part;
        Fixture f;
        QVERIFY(f.open());
        f.canvas.resize(600, 450);
        f.canvas.show();
        f.canvas.zoomToFullExtent();
        OpenSWMMVisMapToolPan pan(&f.canvas);
        f.canvas.setActiveTool(&pan);
        // Made while the panel is open, as when the user switches from the 2D map to the 3D one.
        openswmmvis::scene::GlobeView globe(&f.canvas);
        globe.setShownOverCanvas(true);
        QVERIFY2(f.panel.features()->addWell(QPointF(25, 15)), qPrintable(f.message()));
        f.panel.showPart(Part::Zones);
        QCoreApplication::processEvents();
        const auto click = [&](const QPointF &map, const QPoint &beside) {
            int x = 0, y = 0;
            globe.toPixelCoords(map.x(), map.y(), x, y);
            const QPoint at = QPoint(x, y) + beside;
            QWidget *under = f.canvas.childAt(at); // the widget Qt gives the click to
            QTest::mouseClick(under, Qt::LeftButton, {}, under->mapFrom(&f.canvas, at));
        };
        click({25, 15}, {40, 40});
        QCOMPARE(f.panel.part(), Part::Zones);
        click({25, 15}, {4, -4});
        QCOMPARE(f.panel.part(), Part::Features);
        QCOMPARE(f.panel.features()->kind(), GroundwaterFeaturesPage::Wells);

        // A well placed by a click, with the tool the canvas hands to the 3D view.
        f.panel.findChild<QPushButton *>("gwFeaturePlace")->click();
        click({5, 25}, {});
        QCOMPARE(f.panel.features()->marks().size(), 2);

        // The outline follows the chosen zone at once, not at the camera's next move.
        struct Paints : QObject {
            int count = 0;
            bool eventFilter(QObject *, QEvent *event) override
            {
                count += event->type() == QEvent::Paint;
                return false;
            }
        } paints;
        f.panel.showPart(Part::Zones);
        f.panel.setCurrentZone(f.zoneNamed("CLAY"));
        QTest::qWait(300);
        globe.sceneOverlay()->installEventFilter(&paints);
        QTest::qWait(300);
        QCOMPARE(paints.count, 0);
        f.panel.setCurrentZone(f.zoneNamed("SAND"));
        QTRY_VERIFY(paints.count > 0);
        QVERIFY(globe.sceneOverlay()->grab().save(f.dir + "/overlay.png"));

        globe.setShownOverCanvas(false); // and back on the 2D canvas
        const auto mark = f.panel.features()->marks().first();
        int x = 0, y = 0;
        f.canvas.toPixelCoords(mark.scene.x(), -mark.scene.y(), x, y);
        QTest::mouseClick(&f.canvas, Qt::LeftButton, {}, QPoint(x + 4, y - 4));
        QCOMPARE(f.panel.part(), Part::Features);
        f.canvas.setActiveTool(nullptr);
    }

    void zoneAndCellChooseEachOther()
    {
        Fixture f;
        QVERIFY(f.open());
        f.select({1, 2});
        QCOMPARE(f.panel.currentZone(), f.zoneNamed("SAND"));
        f.select({0});
        QCOMPARE(f.panel.currentZone(), f.zoneNamed("Cells 1, 8"));
        f.select({0, 1}); // two zones: the choice stays
        QCOMPARE(f.panel.currentZone(), f.zoneNamed("Cells 1, 8"));
        // Cells 1 and 8 do not touch, so the outline is both full squares.
        QCOMPARE(f.mesh->groundwaterZoneOutline(f.panel.currentZone()).size(), 8);
        // CLAY is cells 5 and 6, in different corners of the second row: they share an edge.
        QCOMPARE(f.mesh->groundwaterZoneOutline(f.zoneNamed("CLAY")).size(), 6);
        auto *list = f.panel.findChild<QTreeWidget *>("gwPanelZones");
        list->setCurrentItem(list->topLevelItem(f.zoneNamed("CLAY")));
        QCOMPARE(f.panel.currentZone(), f.zoneNamed("CLAY"));
        QCOMPARE(f.field("KS")->text(), QString("0.1"));
        QCOMPARE(f.selection.selection().size(), 2); // the zone does not change the selection
    }

    void fieldEditIsUndoable()
    {
        Fixture f;
        QVERIFY(f.open());
        f.panel.setCurrentZone(f.zoneNamed("Cells 1, 8"));
        const auto before = f.rows();
        QSignalSpy edited(&f.model, &SWMMModelLayer::modelEdited);
        f.type("KS", "12.5");
        QCOMPARE(edited.size(), 1);
        QCOMPARE(f.engineKs(0), 12.5);
        QCOMPARE(f.engineKs(7), 12.5);
        QCOMPARE(f.engineKs(1), 50.0);
        QCOMPARE(f.panel.currentZone(), f.zoneNamed("Cells 1, 8"));
        f.undo();
        QCOMPARE(f.rows(), before);
        f.redo();
        QCOMPARE(f.engineKs(0), 12.5);
        // Leaving a field without typing writes nothing.
        const int steps = f.canvas.undoStack()->count();
        QTest::keyClick(f.field("KS"), Qt::Key_Return);
        QCOMPARE(f.canvas.undoStack()->count(), steps);
    }

    void refusedValuesKeepTheOldOne()
    {
        Fixture f;
        QVERIFY(f.open());
        f.panel.setCurrentZone(f.zoneNamed("SAND"));
        const auto before = f.rows();
        const QVector<QPair<const char *, QString>> bad{
            {"KS", "0"},      {"KS", "abc"},    {"ZS", "-1"},  {"THETA_S", "1.5"},
            {"THETA_R", ".6"}, {"HG0", "6"},    {"HG0", "-2"}, {"C_LOSS", "-1"}};
        for (const auto &[key, text] : bad) {
            const QString shown = f.field(key)->text();
            f.type(key, text);
            QCOMPARE(f.rows(), before);
            QCOMPARE(f.field(key)->text(), shown);
            QVERIFY2(!f.message().isEmpty(), key);
        }
        QCOMPARE(f.canvas.undoStack()->count(), 0);
        f.type("HG0", "2");
        QCOMPARE(f.rows()[3].optional["HG0"], 2.0);
        f.type("HG0", "");
        QCOMPARE(f.rows()[3].optional["HG0"], -1.0);
    }

    void dragEqualsTheField()
    {
        Fixture f;
        QVERIFY(f.open());
        f.panel.setCurrentZone(f.zoneNamed("SAND"));
        f.type("HG0", "2");
        auto *view = f.panel.findChild<AquiferColumnView *>("gwPanelColumn");
        view->resize(360, 170);
        const auto drag = [&](double from, double to, bool cancel = false) {
            const auto at = [&](double depth) {
                return QPoint(100, qRound(view->yOfDepth(depth)));
            };
            const QPoint a = at(from), b = at(to);
            QTest::mousePress(view, Qt::LeftButton, {}, a);
            QTest::mouseMove(view, b);
            if (cancel)
                QTest::keyClick(view, Qt::Key_Escape);
            QTest::mouseRelease(view, Qt::LeftButton, {}, b);
        };
        // The water table, from 3 deep to 1.5 deep: 3.5 above the base, give or take a pixel.
        drag(3, 1.5);
        const double dragged = f.rows()[3].optional["HG0"];
        QVERIFY2(std::abs(dragged - 3.5) < .1, qPrintable(QString::number(dragged)));
        QCOMPARE(f.field("HG0")->text(), QString::number(dragged, 'g', 10));
        // Typing what the field shows stores exactly the same number.
        f.type("HG0", "2");
        f.type("HG0", QString::number(dragged, 'g', 10));
        QCOMPARE(f.rows()[3].optional["HG0"], dragged);
        // Past the ground stops at the ground; below the base stops at the base.
        drag(5 - dragged, -3);
        QCOMPARE(f.rows()[3].optional["HG0"], 5.0);
        drag(0, 40);
        QCOMPARE(f.rows()[3].optional["HG0"], 0.0);
        f.type("HG0", "2");
        // The base stops at the water table's height, so the row stays valid.
        drag(5, 0.2);
        QCOMPARE(f.rows()[3].zs, 2.0);
        f.type("ZS", "5");
        const auto before = f.rows();
        drag(5, 3.5, true); // Esc
        QCOMPARE(f.rows(), before);
        QCOMPARE(f.field("ZS")->text(), QString("5"));
    }

    void soilLawAndClosure()
    {
        Fixture f;
        QVERIFY(f.open());
        f.panel.setCurrentZone(f.zoneNamed("CLAY"));
        auto *soil = f.panel.findChild<QComboBox *>("gwPanelSoil");
        QCOMPARE(soil->currentIndex(), 0); // the model's
        QVERIFY(f.field("N")->isHidden());
        const auto before = f.rows();
        soil->setCurrentIndex(4);
        emit soil->activated(4);
        QCOMPARE(f.rows()[4].optional["SOIL_CHAR"], double(SWMM_GW2D_SOIL_VAN_GENUCHTEN));
        QCOMPARE(f.rows()[4].optional["SOIL_CHAR_SET"], 1.0);
        QVERIFY(!f.field("N")->isHidden());
        f.type("N", "1.3");
        QCOMPARE(f.rows()[4].optional["N"], 1.3);
        f.type("N", "0.9");
        QCOMPARE(f.rows()[4].optional["N"], 1.3);
        soil->setCurrentIndex(0);
        emit soil->activated(0);
        QCOMPARE(f.rows()[4].optional["SOIL_CHAR_SET"], 0.0);
        auto *closure = f.panel.findChild<QComboBox *>("gwPanelClosure");
        closure->setCurrentIndex(4);
        emit closure->activated(4);
        QVERIFY(!f.field("M_LAYERS")->isHidden());
        f.type("M_LAYERS", "6");
        QCOMPARE(f.rows()[4].optional["M_LAYERS"], 6.0);
        while (f.canvas.undoStack()->canUndo())
            f.undo();
        QCOMPARE(f.rows(), before);
    }

    void newZoneByTagAndByCell()
    {
        Fixture f;
        QVERIFY(f.open());
        const auto rows = f.rows();
        const auto tags = f.tags();
        f.select({8, 9});
        // Untagged cells can take a new tag; cells that share SAND with others keep theirs.
        QVERIFY(adviseZoneTag(rows, tags, {8, 9}).byTag);
        QVERIFY(adviseZoneTag(rows, tags, {8, 9}).tag.isEmpty());
        QVERIFY(!adviseZoneTag(rows, tags, {0, 1}).byTag);
        QVERIFY(f.panel.createZone("Made ground"));
        QCOMPARE(f.zones().zones[f.panel.currentZone()].name, QString("Made_ground"));
        QCOMPARE(f.rows().size(), rows.size() + 1);
        QCOMPARE(f.tags()[8], QString("Made_ground"));
        QCOMPARE(f.layerTags(), f.tags());
        QCOMPARE(f.engineKs(8), 1.0); // starts with the values the cells had
        f.undo();
        QCOMPARE(f.rows(), rows);
        QCOMPARE(f.tags(), tags);
        QCOMPARE(f.layerTags(), tags);
        f.redo();
        QCOMPARE(f.tags()[9], QString("Made_ground"));
        f.undo();
        // By cell: the tags stay, and the new rows replace the cells' own.
        f.select({0, 1});
        QVERIFY(f.panel.createZone({}));
        QCOMPARE(f.tags(), tags);
        QCOMPARE(f.zones().zones[f.panel.currentZone()].cells, 3); // 1, 2 and 8 hold equal rows
        QVERIFY(f.panel.setZoneValue("KS", 8));
        QCOMPARE(f.engineKs(1), 8.0);
        // A tag other cells carry would grow the zone past the selection.
        f.select({8});
        const auto now = f.rows();
        QVERIFY(!f.panel.createZone("SAND"));
        QVERIFY(!f.message().isEmpty());
        QCOMPARE(f.rows(), now);
    }

    void firstZoneCoversEveryCell()
    {
        Fixture f;
        QVERIFY(f.open(false));
        QCOMPARE(f.zones().zones.size(), 0);
        auto *button = f.panel.findChild<QPushButton *>("gwPanelNewZone");
        QVERIFY(button->isEnabled());
        button->click();
        QCOMPARE(f.zones().zones.size(), 1);
        QCOMPARE(f.zones().zones[0].cells, kCells);
        f.undo();
        QCOMPARE(f.rows().size(), 0);
    }

    void cellsMoveBetweenZones()
    {
        Fixture f;
        QVERIFY(f.open());
        const auto rows = f.rows();
        const auto tags = f.tags();
        f.select({7, 8}); // cell 8 has a row of its own, cell 9 uses the all-cells row
        f.panel.setCurrentZone(f.zoneNamed("CLAY"));
        QVERIFY(f.panel.addSelectedCells());
        QCOMPARE(f.engineKs(7), .1);
        QCOMPARE(f.engineKs(8), .1);
        QCOMPARE(f.zones().zones[f.panel.currentZone()].name, QString("CLAY"));
        QCOMPARE(f.zones().zones[f.panel.currentZone()].cells, 4);
        f.undo();
        QCOMPARE(f.rows(), rows);
        QCOMPARE(f.tags(), tags);
        // Back to the all-cells zone: cells of a tag with a zone lose the tag.
        f.select({4});
        f.panel.setCurrentZone(f.zoneNamed("All cells"));
        QVERIFY(f.panel.addSelectedCells());
        QCOMPARE(f.engineKs(4), 1.0);
        QCOMPARE(f.tags()[4], QString());
        f.undo();
        QCOMPARE(f.tags(), tags);
    }

    void movingKeepsTagsOtherTablesUse()
    {
        Fixture f;
        QVERIFY(f.open());
        // Unsaved tags on the map are refused rather than overwritten.
        QVERIFY(f.mesh->applyMeshTriangleTag(11, "EDITED"));
        f.select({8});
        f.panel.setCurrentZone(f.zoneNamed("CLAY"));
        const auto rows = f.rows();
        QVERIFY(!f.panel.addSelectedCells());
        QVERIFY(!f.message().isEmpty());
        QCOMPARE(f.rows(), rows);
        // A tag another table uses stays, and the cell gets a row of its own.
        const QMap<QString, QStringList> usage{{"SAND", {"[2D_AQUIFER]", "[2D_COVERAGES]"}}};
        const auto &map = f.zones();
        const auto edit =
            moveCellsToZone(rows, f.tags(), {1}, map.zones[f.zoneNamed("CLAY")], usage);
        QVERIFY(edit.error.isEmpty());
        QVERIFY(edit.tagsAfter.isEmpty());
        QCOMPARE(edit.after.size(), rows.size() + 1);
        QCOMPARE(edit.after.last().cell, 1);
        QCOMPARE(edit.after.last().ks, .1);
        QVERIFY(edit.note.contains("[2D_COVERAGES]"));
    }

    void deletedZoneFallsBack()
    {
        Fixture f;
        QVERIFY(f.open());
        const auto rows = f.rows();
        f.panel.setCurrentZone(f.zoneNamed("SAND"));
        QVERIFY(f.panel.deleteZone());
        QCOMPARE(f.engineKs(1), 1.0); // not the replaced SAND row (99)
        QCOMPARE(f.engineKs(0), 5.0);
        f.undo();
        QCOMPARE(f.rows(), rows);
    }

    void switchedOffIsReadOnly()
    {
        Fixture f;
        QVERIFY(f.open());
        QCOMPARE(swmm_options_set_ext(f.model.engine(), "GROUNDWATER", "NO"), SWMM_OK);
        f.panel.refresh();
        const auto rows = f.rows();
        auto *banner = f.panel.findChild<QLabel *>("gwPanelBanner");
        QVERIFY(!banner->isHidden());
        QVERIFY(banner->text().contains("off"));
        QVERIFY(f.field("KS")->isReadOnly());
        QVERIFY(!f.panel.findChild<QPushButton *>("gwPanelDeleteZone")->isEnabled());
        QVERIFY(!f.panel.setZoneValue("KS", 4));
        QCOMPARE(f.rows(), rows);
        QCOMPARE(f.zones().zones.size(), 5); // still shown
    }

    void saveAndReopen_data()
    {
        QTest::addColumn<QString>("name");
        QTest::addColumn<QByteArray>("plugin"); // as Save As picks it; empty for .inp
        QTest::newRow("inp") << "saved.inp" << QByteArray();
        QTest::newRow("gpkg") << "saved.gpkg"
                              << QByteArray("org.hydrocouple.openswmm.plugins.geopackage");
    }
    void saveAndReopen()
    {
        QFETCH(QString, name);
        QFETCH(QByteArray, plugin);
        Fixture f;
        QVERIFY(f.open());
        f.select({8, 9});
        QVERIFY(f.panel.createZone("FILL"));
        QVERIFY(f.panel.setZoneValue("HG0", 1.25));
        QVERIFY(f.panel.setZoneValue("SOIL_CHAR", SWMM_GW2D_SOIL_VAN_GENUCHTEN));
        QVERIFY(f.panel.setZoneValue("N", 1.37));
        const QString path = f.dir + "/" + name;
        QFile::remove(path);
        const QByteArray file = path.toUtf8();
        QCOMPARE(plugin.isEmpty() ? swmm_model_write(f.model.engine(), file.constData())
                                  : swmm_model_write_with_plugin(f.model.engine(), file.constData(),
                                                                 plugin.constData()),
                 SWMM_OK);
        SWMMModelLayer again{QString()};
        again.setModelFilePath(path);
        QList<QString> warnings, errors;
        QVERIFY2(again.loadModel(warnings, errors), qPrintable(errors.join("; ")));
        AquiferSnapshot s;
        QVERIFY(readAquiferSnapshot(again.engine(), &s, nullptr));
        QCOMPARE(s.rows, f.rows());
        QStringList tags;
        QVERIFY(readAquiferCellTags(again.engine(), &tags));
        QCOMPARE(tags, f.tags());
    }

    void pictures()
    {
        Fixture f;
        QVERIFY(f.open());
        f.panel.setCurrentZone(f.zoneNamed("SAND"));
        f.type("HG0", "2");
        QVERIFY(f.picture("zones", 800));
        QVERIFY(f.panel.setZoneValue("SOIL_CHAR", SWMM_GW2D_SOIL_VAN_GENUCHTEN));
        QVERIFY(f.panel.setZoneValue("CLOSURE", SWMM_GW2D_CLOSURE_SIGMA));
        QVERIFY(f.panel.setZoneValue("M_LAYERS", 8));
        QVERIFY(f.picture("layers", 800));
        f.select({8, 9});
        f.panel.findChild<QPushButton *>("gwPanelNewZone")->click();
        QVERIFY(f.picture("new_zone", 960));
        f.panel.findChild<QPushButton *>("gwNewZoneCancel")->click();
        f.type("KS", "0");
        QVERIFY(f.picture("error", 800));
    }
};

QTEST_MAIN(TestGroundwaterPanel)
#include "test_groundwaterpanel.moc"
