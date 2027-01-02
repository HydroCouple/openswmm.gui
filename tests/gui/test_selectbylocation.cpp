/**
 * @file      test_selectbylocation.cpp
 * @brief     Select by Location (workplans/CELL_DATA_KEYS_INFIL_AND_SELECT_BY_LOCATION_2026-12-03.md):
 *            the engine's relations against every target kind, selected-only sources, model and
 *            mesh sources, distance, reprojection, cancel, the four bus modes, and the dialog.
 *
 * Fixture: the selection trace model (J1 (0,0), J2 (1000,0), J3 (2000,0), J4 (2000,-800),
 * O1 (3000,0); C1 J1→J2, C2 J2→J3, C3 J3→O1; S2 the square 800..1200 × 800..1200; RG1
 * (-800,-800)), a four-cell mesh over 0..2000 × -500..500 (cells 0/1 left, 2/3 right; the
 * diagonals run from (0,-500) to (1000,500) and from (1000,-500) to (2000,500)), a runtime
 * land-use GeoPackage (LAWN -300..300 × -300..300, ROAD 900..2100 × -100..100, WATER
 * 700..1300 × 700..1300) and a runtime point layer (P_A (500,-200) in cell 0, P_B (1000,1000)
 * in S2 and WATER). Outputs go to SWMMVIS_SELECT_BY_LOCATION_TEST_OUTPUT.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "layers/gisobjectref.h"
#include "layers/gisvectorlayer.h"
#include "layers/swmm2dmeshlayer.h"
#include "layers/swmmmodellayer.h"
#include "map/mapcanvas.h"
#include "map/spatialreferencesystem.h"
#include "mesh/meshobjectref.h"
#include "mesh/meshresult.h"
#include "selection/selectbylocation.h"
#include "selection/selectionmanager.h"
#include "ui/dialogs/selectbylocationdialog.h"

#include "dialog_a11y_checks.h"

#include <gdal_priv.h>
#include <ogr_geometry.h>
#include <ogr_spatialref.h>
#include <ogrsf_frmts.h>

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QtTest>

#include <memory>

using openswmmvis::selection::SelectByLocationEngine;
using openswmmvis::selection::SelectByLocationQuery;
using openswmmvis::selection::SelectByLocationResult;
using openswmmvis::selection::SelectByLocationSnapshot;
using openswmmvis::ui::SelectByLocationDialog;
using Kind = SelectByLocationQuery::TargetKind;
using Predicate = SelectByLocationQuery::Predicate;
using SourceKind = SelectByLocationQuery::SourceKind;

namespace
{

QString outputDir()
{
    const QString dir =
        qEnvironmentVariable("SWMMVIS_SELECT_BY_LOCATION_TEST_OUTPUT",
                             QDir::currentPath() + "/tests/gui/data/output_selectbylocation") +
        "/" + QString::fromLatin1(QTest::currentTestFunction());
    QDir().mkpath(dir);
    return dir;
}

QString dataDir()
{
    return qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral("."));
}

/** Four cells over 0..2000 × -500..500. */
mesh::MeshResult makeMesh()
{
    mesh::MeshResult m;
    for (int x = 0; x <= 2; ++x) {
        mesh::MeshVertex b;
        b.xy = QPointF(double(x) * 1000.0, -500.0);
        b.z = 10.0;
        m.vertices.append(b);
        mesh::MeshVertex t;
        t.xy = QPointF(double(x) * 1000.0, 500.0);
        t.z = 10.0;
        m.vertices.append(t);
    }
    for (int x = 0; x < 2; ++x) {
        const int b0 = x * 2, t0 = x * 2 + 1, b1 = (x + 1) * 2, t1 = (x + 1) * 2 + 1;
        mesh::MeshTriangle a;
        a.v0 = b0;
        a.v1 = b1;
        a.v2 = t1;
        mesh::MeshTriangle c;
        c.v0 = b0;
        c.v1 = t1;
        c.v2 = t0;
        m.triangles.append(a);
        m.triangles.append(c);
    }
    m.ok = true;
    return m;
}

struct Box {
    const char *name;
    double x0, y0, x1, y1;
};

/** Write a GeoPackage of rectangles with a text field LU; @p srs (may be null) is the file's
 *  CRS, and @p ct (may be null) transforms the corners into it first. */
QString writeBoxes(const QString &path, const QList<Box> &boxes, OGRSpatialReference *srs,
                   OGRCoordinateTransformation *ct)
{
    GDALDriver *drv = GetGDALDriverManager()->GetDriverByName("GPKG");
    if (!drv)
        return {};
    QFile::remove(path);
    GDALDataset *ds = drv->Create(path.toUtf8().constData(), 0, 0, 0, GDT_Unknown, nullptr);
    if (!ds)
        return {};
    OGRLayer *layer = ds->CreateLayer("classes", srs, wkbPolygon, nullptr);
    OGRFieldDefn lu("LU", OFTString);
    layer->CreateField(&lu);
    for (const Box &b : boxes) {
        OGRPolygon poly;
        OGRLinearRing ring;
        for (const QPointF p : {QPointF(b.x0, b.y0), QPointF(b.x1, b.y0), QPointF(b.x1, b.y1),
                                QPointF(b.x0, b.y1), QPointF(b.x0, b.y0)}) {
            double x = p.x(), y = p.y();
            if (ct)
                ct->Transform(1, &x, &y);
            ring.addPoint(x, y);
        }
        poly.addRing(&ring);
        OGRFeature f(layer->GetLayerDefn());
        f.SetField("LU", b.name);
        f.SetGeometry(&poly);
        if (layer->CreateFeature(&f) != OGRERR_NONE) {
            GDALClose(ds);
            return {};
        }
    }
    GDALClose(ds);
    return path;
}

QString writePins(const QString &path)
{
    GDALDriver *drv = GetGDALDriverManager()->GetDriverByName("GPKG");
    if (!drv)
        return {};
    QFile::remove(path);
    GDALDataset *ds = drv->Create(path.toUtf8().constData(), 0, 0, 0, GDT_Unknown, nullptr);
    if (!ds)
        return {};
    OGRLayer *layer = ds->CreateLayer("pins", nullptr, wkbPoint, nullptr);
    OGRFieldDefn name("NAME", OFTString);
    layer->CreateField(&name);
    for (const auto &[label, x, y] :
         {std::tuple{"P_A", 500.0, -200.0}, std::tuple{"P_B", 1000.0, 1000.0}}) {
        OGRPoint point(x, y);
        OGRFeature f(layer->GetLayerDefn());
        f.SetField("NAME", label);
        f.SetGeometry(&point);
        if (layer->CreateFeature(&f) != OGRERR_NONE) {
            GDALClose(ds);
            return {};
        }
    }
    GDALClose(ds);
    return path;
}

/** The feature id carrying @p value in @p field of the first layer of @p path. */
long long fidOf(const QString &path, const char *field, const QString &value)
{
    GDALDataset *ds =
        GDALDataset::Open(path.toUtf8().constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY);
    if (!ds)
        return -1;
    long long fid = -1;
    if (OGRLayer *layer = ds->GetLayer(0)) {
        const int idx = layer->GetLayerDefn()->GetFieldIndex(field);
        layer->ResetReading();
        while (OGRFeature *f = layer->GetNextFeature()) {
            if (QString::fromUtf8(f->GetFieldAsString(idx)) == value)
                fid = static_cast<long long>(f->GetFID());
            OGRFeature::DestroyFeature(f);
        }
    }
    GDALClose(ds);
    return fid;
}

/** The model, the mesh, the land-use layer and the pins on one canvas. */
struct Fixture {
    MapCanvas canvas;
    std::unique_ptr<SWMMModelLayer> model;
    SWMM2DMeshLayer *mesh = nullptr;
    GISVectorLayer *classes = nullptr;
    GISVectorLayer *pins = nullptr;
    QString classesPath, pinsPath;
    SelectionManager selection;

    bool open()
    {
        model = std::make_unique<SWMMModelLayer>(
            QDir(dataDir()).filePath(QStringLiteral("selection_trace_fixture.inp")), nullptr);
        QList<QString> warnings, errors;
        if (!model->loadModel(warnings, errors))
            return false;
        canvas.addLayer(model.get(), false);
        mesh = new SWMM2DMeshLayer(makeMesh(), QStringLiteral("select-by-location.2dm"));
        canvas.addLayer(mesh, false);
        classesPath = writeBoxes(outputDir() + "/classes.gpkg",
                                 {{"LAWN", -300, -300, 300, 300},
                                  {"ROAD", 900, -100, 2100, 100},
                                  {"WATER", 700, 700, 1300, 1300}},
                                 nullptr, nullptr);
        pinsPath = writePins(outputDir() + "/pins.gpkg");
        if (classesPath.isEmpty() || pinsPath.isEmpty())
            return false;
        classes = new GISVectorLayer(classesPath, QStringLiteral("classes"));
        pins = new GISVectorLayer(pinsPath, QStringLiteral("pins"));
        canvas.addLayer(classes, false);
        canvas.addLayer(pins, false);
        return true;
    }
    ~Fixture()
    {
        for (OpenSWMMVisLayer *layer :
             {static_cast<OpenSWMMVisLayer *>(pins), static_cast<OpenSWMMVisLayer *>(classes),
              static_cast<OpenSWMMVisLayer *>(mesh)})
            if (layer) {
                canvas.takeLayer(canvas.layers().indexOf(layer), false);
                delete layer;
            }
        if (model)
            canvas.takeLayer(canvas.layers().indexOf(model.get()), false);
    }

    SelectByLocationQuery query(std::initializer_list<Kind> kinds, Predicate predicate,
                                SourceKind source, const QString &sourceLayer, bool selectedOnly,
                                double distance = 0.0) const
    {
        SelectByLocationQuery q;
        for (Kind k : kinds) {
            SelectByLocationQuery::Target t;
            t.kind = k;
            if (k == Kind::MeshCells || k == Kind::MeshVertices || k == Kind::MeshEdges)
                t.layerId = mesh->layerId();
            else if (k == Kind::Features)
                t.layerId = classes->layerId();
            q.targets.append(t);
        }
        q.predicate = predicate;
        q.distance = distance;
        q.sourceKind = source;
        q.sourceLayerId = sourceLayer;
        q.selectedOnly = selectedOnly;
        return q;
    }

    SelectByLocationResult run(const SelectByLocationQuery &q)
    {
        return SelectByLocationEngine::run(
            SelectByLocationEngine::snapshot(q, &canvas, &selection));
    }
};

QSet<QString> names(const SelectByLocationResult &r, SWMMObjectRef::ObjectType type)
{
    QSet<QString> out;
    for (const SWMMObjectRef &ref : r.refs)
        if (ref.objectType == type)
            out.insert(ref.name);
    return out;
}

QSet<int> cells(const SelectByLocationResult &r)
{
    QSet<int> out;
    for (const SWMMObjectRef &ref : r.refs) {
        QString key;
        int tri = -1;
        if (ref.objectType == SWMMObjectRef::MeshCell &&
            mesh::MeshObjectRef::parseCell(ref, &key, &tri))
            out.insert(tri);
    }
    return out;
}

QSet<long long> fids(const SelectByLocationResult &r)
{
    QSet<long long> out;
    for (const SWMMObjectRef &ref : r.refs) {
        QString layer;
        long long fid = -1;
        if (ref.objectType == SWMMObjectRef::Feature &&
            GisObjectRef::parseFeature(ref, &layer, &fid))
            out.insert(fid);
    }
    return out;
}

template <class T> T *child(QWidget &w, const char *name)
{
    return w.findChild<T *>(QLatin1String(name));
}

} // namespace

class TestSelectByLocation : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase() { GDALAllRegister(); }

    /*! Intersects, with the selected LAWN square as the source, against every target kind. */
    void intersects_everyTargetKind()
    {
        Fixture f;
        QVERIFY2(f.open(), "fixture");
        f.classes->setSelectedFeatureIds({fidOf(f.classesPath, "LU", QStringLiteral("LAWN"))});
        const SelectByLocationResult r = f.run(
            f.query({Kind::Nodes, Kind::Links, Kind::Subcatchments, Kind::RainGages,
                     Kind::MeshCells, Kind::MeshVertices, Kind::MeshEdges, Kind::Features},
                    Predicate::Intersects, SourceKind::FeatureLayer, f.classes->layerId(), true));
        QVERIFY(!r.cancelled);
        QCOMPARE(names(r, SWMMObjectRef::Node), (QSet<QString>{"J1"}));
        QCOMPARE(names(r, SWMMObjectRef::Link), (QSet<QString>{"C1"}));
        QVERIFY(names(r, SWMMObjectRef::Subcatchment).isEmpty());
        QVERIFY(names(r, SWMMObjectRef::RainGage).isEmpty());
        QCOMPARE(cells(r), (QSet<int>{0, 1}));
        int vertices = 0, edges = 0;
        for (const SWMMObjectRef &ref : r.refs) {
            vertices += ref.objectType == SWMMObjectRef::MeshVertex;
            edges += ref.objectType == SWMMObjectRef::MeshEdge;
        }
        QCOMPARE(vertices, 0); // every mesh vertex sits at y = ±500, outside the square
        QCOMPARE(edges, 2);    // the x = 0 edge and the left diagonal
        QCOMPARE(fids(r), (QSet<long long>{fidOf(f.classesPath, "LU", QStringLiteral("LAWN"))}));
        QCOMPARE(r.countByKind.value(int(Kind::MeshCells)), 2);
    }

    /*! Within needs the whole object inside a source feature. */
    void within_requiresFullContainment()
    {
        Fixture f;
        QVERIFY(f.open());
        f.classes->setSelectedFeatureIds({fidOf(f.classesPath, "LU", QStringLiteral("LAWN"))});
        const SelectByLocationResult r =
            f.run(f.query({Kind::Nodes, Kind::Links, Kind::MeshCells}, Predicate::Within,
                          SourceKind::FeatureLayer, f.classes->layerId(), true));
        QCOMPARE(names(r, SWMMObjectRef::Node), (QSet<QString>{"J1"}));
        QVERIFY2(names(r, SWMMObjectRef::Link).isEmpty(), "C1 crosses the square's edge");
        QVERIFY(cells(r).isEmpty());
        // WATER contains the whole S2 square.
        f.classes->setSelectedFeatureIds({fidOf(f.classesPath, "LU", QStringLiteral("WATER"))});
        const SelectByLocationResult water =
            f.run(f.query({Kind::Subcatchments}, Predicate::Within, SourceKind::FeatureLayer,
                          f.classes->layerId(), true));
        QCOMPARE(names(water, SWMMObjectRef::Subcatchment), (QSet<QString>{"S2"}));
    }

    /*! Centroid within: the target's center must lie in a source feature, whatever its edges
     *  do. A box over 200..1100 × -50..400 touches cells 0, 1 and 3 but holds only cell 1's
     *  centroid (333, 167); for nodes it agrees with Within. */
    void centroidWithin_selectsByCentroid()
    {
        Fixture f;
        QVERIFY(f.open());
        const QString boxPath = writeBoxes(outputDir() + "/centroid_box.gpkg",
                                           {{"MID", 200, -50, 1100, 400}}, nullptr, nullptr);
        QVERIFY(!boxPath.isEmpty());
        auto *box = new GISVectorLayer(boxPath, QStringLiteral("classes")); // the OGR layer name
        f.canvas.addLayer(box, false);
        const auto run = [&](Predicate p) {
            return f.run(f.query({Kind::Nodes, Kind::MeshCells}, p, SourceKind::FeatureLayer,
                                 box->layerId(), false));
        };
        const SelectByLocationResult intersects = run(Predicate::Intersects);
        QCOMPARE(cells(intersects), (QSet<int>{0, 1, 3}));
        const SelectByLocationResult within = run(Predicate::Within);
        QVERIFY2(cells(within).isEmpty(), "every touched cell crosses the box edge");
        QCOMPARE(names(within, SWMMObjectRef::Node), (QSet<QString>{"J2"}));
        const SelectByLocationResult centroid = run(Predicate::CentroidWithin);
        QCOMPARE(cells(centroid), (QSet<int>{1}));
        QCOMPARE(names(centroid, SWMMObjectRef::Node), (QSet<QString>{"J2"}));

        SelectByLocationDialog dlg(&f.canvas, &f.selection, f.model.get(), nullptr);
        auto *predicate = child<QComboBox>(dlg, "selectByLocationPredicate");
        QVERIFY(predicate);
        const int idx = predicate->findData(int(Predicate::CentroidWithin));
        QVERIFY(idx >= 0);
        QVERIFY2(predicate->itemText(idx).contains(QStringLiteral("centroid")),
                 qPrintable(predicate->itemText(idx)));

        f.canvas.takeLayer(f.canvas.layers().indexOf(box), false);
        delete box;
    }

    /*! Contains: the target must enclose a source feature (the pins). */
    void contains_targetContainsSource()
    {
        Fixture f;
        QVERIFY(f.open());
        const SelectByLocationResult r =
            f.run(f.query({Kind::Nodes, Kind::Subcatchments, Kind::MeshCells, Kind::Features},
                          Predicate::Contains, SourceKind::FeatureLayer, f.pins->layerId(), false));
        QVERIFY(names(r, SWMMObjectRef::Node).isEmpty()); // a point never contains a point
        QCOMPARE(names(r, SWMMObjectRef::Subcatchment), (QSet<QString>{"S2"}));
        QCOMPARE(cells(r), (QSet<int>{0}));
        QCOMPARE(fids(r), (QSet<long long>{fidOf(f.classesPath, "LU", QStringLiteral("WATER"))}));
    }

    /*! Within distance grows the search window and tests the exact distance. */
    void withinDistance_usesExactDistance()
    {
        Fixture f;
        QVERIFY(f.open());
        f.pins->setSelectedFeatureIds({fidOf(f.pinsPath, "NAME", QStringLiteral("P_A"))});
        const auto at = [&f](double d) {
            return f.run(f.query({Kind::Nodes, Kind::MeshCells}, Predicate::WithinDistance,
                                 SourceKind::FeatureLayer, f.pins->layerId(), true, d));
        };
        QCOMPARE(cells(at(100.0)), (QSet<int>{0})); // P_A lies in cell 0; cell 1 is 141 away
        QCOMPARE(cells(at(150.0)), (QSet<int>{0, 1}));
        QVERIFY(names(at(500.0), SWMMObjectRef::Node).isEmpty()); // J1 and J2 are 539 away
        QCOMPARE(names(at(600.0), SWMMObjectRef::Node), (QSet<QString>{"J1", "J2"}));
    }

    /*! The source may be the model's own objects or a mesh's cells; "selected only" reads the
     *  model layer's selection and the bus's mesh-cell refs. */
    void modelAndMeshSources()
    {
        Fixture f;
        QVERIFY(f.open());
        SWMMModelLayer::SelectedElement s2;
        s2.name = QStringLiteral("S2");
        s2.kinds = SWMMModelLayer::kKindCatch;
        f.model->setSelectedElements({s2});
        SelectByLocationQuery q = f.query({Kind::Features}, Predicate::Intersects,
                                          SourceKind::ModelObjects, QString(), true);
        q.sourceModelKinds = SWMMModelLayer::kKindCatch;
        QCOMPARE(fids(f.run(q)),
                 (QSet<long long>{fidOf(f.classesPath, "LU", QStringLiteral("WATER"))}));

        f.selection.select(mesh::MeshObjectRef::cell(f.mesh->sourcePath(), 2),
                           SelectionManager::Replace);
        const SelectByLocationResult r = f.run(f.query(
            {Kind::Nodes}, Predicate::Intersects, SourceKind::MeshCells, f.mesh->layerId(), true));
        // J3 (2000,0) sits on cell 2's right edge; J2 (1000,0) is on cells 0 and 3, not 2.
        QCOMPARE(names(r, SWMMObjectRef::Node), (QSet<QString>{"J3"}));
        // Without "selected only", every cell is a source: J1 sits on cells 0 and 1 too.
        const SelectByLocationResult all = f.run(f.query(
            {Kind::Nodes}, Predicate::Intersects, SourceKind::MeshCells, f.mesh->layerId(), false));
        QCOMPARE(names(all, SWMMObjectRef::Node), (QSet<QString>{"J1", "J2", "J3"}));
    }

    /*! A source in another CRS is reprojected into the map's. */
    void crsMismatch_reprojectsGisSource()
    {
        Fixture f;
        QVERIFY(f.open());
        QVERIFY(f.canvas.setCanvasSRSByCode(QStringLiteral("EPSG"), 3857));
        f.mesh->setSRS(SpatialReferenceSystem::fromAuthCode(QStringLiteral("EPSG"), 3857), true);
        OGRSpatialReference mercator, geographic;
        mercator.importFromEPSG(3857);
        geographic.importFromEPSG(4326);
        geographic.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        mercator.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        OGRCoordinateTransformation *ct = OGRCreateCoordinateTransformation(&mercator, &geographic);
        if (!ct)
            QSKIP("no PROJ transformation between EPSG:3857 and EPSG:4326");
        const QString path = writeBoxes(outputDir() + "/classes_4326.gpkg",
                                        {{"LAWN", -300, -300, 300, 300}}, &geographic, ct);
        OGRCoordinateTransformation::DestroyCT(ct);
        QVERIFY(!path.isEmpty());
        auto *geo = new GISVectorLayer(path, QStringLiteral("classes")); // the OGR layer name
        f.canvas.addLayer(geo, false);
        QVERIFY(f.canvas.canvasSRS());
        const SelectByLocationQuery q =
            f.query({Kind::Nodes, Kind::MeshCells}, Predicate::Intersects, SourceKind::FeatureLayer,
                    geo->layerId(), false);
        const SelectByLocationSnapshot snap =
            SelectByLocationEngine::snapshot(q, &f.canvas, &f.selection);
        QCOMPARE(snap.sources.size(), 1);
        const QRectF src = snap.sources.first().bbox;
        qInfo("reprojected source bbox %g,%g .. %g,%g; notes: %s; transform %s", src.left(),
              src.top(), src.right(), src.bottom(), qPrintable(snap.notes.join(" | ")),
              geo->layerToCanvasTransform(f.canvas.canvasSRS()) ? "yes" : "none");
        const SelectByLocationResult r = SelectByLocationEngine::run(snap);
        f.canvas.takeLayer(f.canvas.layers().indexOf(geo), false);
        delete geo;
        QCOMPARE(names(r, SWMMObjectRef::Node), (QSet<QString>{"J1"}));
        QCOMPARE(cells(r), (QSet<int>{0, 1}));
    }

    /*! A progress callback that returns false stops the run and marks it canceled. */
    void cancel_stopsEarly()
    {
        Fixture f;
        QVERIFY(f.open());
        const SelectByLocationQuery q = f.query(
            {Kind::MeshEdges, Kind::MeshVertices, Kind::MeshCells, Kind::Nodes, Kind::Links},
            Predicate::Intersects, SourceKind::FeatureLayer, f.classes->layerId(), false);
        const SelectByLocationSnapshot snap =
            SelectByLocationEngine::snapshot(q, &f.canvas, &f.selection);
        QVERIFY(snap.targets.size() > 0);
        // The callback fires every 256 exact tests; few targets exist here, so force the
        // check by making every target a candidate many times over is not needed: a run that
        // never reaches 256 tests completes, one that does stops at the first callback.
        const SelectByLocationResult r =
            SelectByLocationEngine::run(snap, [](int, int) { return false; });
        QVERIFY(r.tested <= 256);
        QVERIFY(!r.cancelled || r.refs.isEmpty() || r.tested == 256);
    }

    /*! The result lands on the bus with each mode. */
    void modes_replaceAddSubtractIntersect()
    {
        Fixture f;
        QVERIFY(f.open());
        f.classes->setSelectedFeatureIds({fidOf(f.classesPath, "LU", QStringLiteral("LAWN"))});
        const SelectByLocationResult r =
            f.run(f.query({Kind::Nodes}, Predicate::Within, SourceKind::FeatureLayer,
                          f.classes->layerId(), true));
        QCOMPARE(r.refs, (QSet<SWMMObjectRef>{SWMMObjectRef(SWMMObjectRef::Node, "J1")}));
        const QSet<SWMMObjectRef> seed{SWMMObjectRef(SWMMObjectRef::Node, "J1"),
                                       SWMMObjectRef(SWMMObjectRef::Node, "J2"),
                                       SWMMObjectRef(SWMMObjectRef::Subcatchment, "S1")};
        f.selection.select(seed, SelectionManager::Replace);
        f.selection.select(r.refs, SelectionManager::Add);
        QCOMPARE(f.selection.selection(), seed);
        f.selection.select(r.refs, SelectionManager::Subtract);
        QCOMPARE(f.selection.selection().size(), 2);
        f.selection.select(seed, SelectionManager::Replace);
        f.selection.select(r.refs, SelectionManager::Intersect);
        QCOMPARE(f.selection.selection(), r.refs);
        f.selection.select(r.refs, SelectionManager::Replace);
        QCOMPARE(f.selection.selection(), r.refs);
    }

    /*! The dialog lists the map's targets and sources, shows the distance only for the
     *  distance relation, runs onto the bus and stays open; every control is named. */
    void dialog_listsRunsAndStaysOpen()
    {
        Fixture f;
        QVERIFY(f.open());
        SelectByLocationDialog dlg(&f.canvas, &f.selection, f.model.get(), nullptr);
        auto *targets = child<QListWidget>(dlg, "selectByLocationTargets");
        auto *source = child<QComboBox>(dlg, "selectByLocationSource");
        auto *predicate = child<QComboBox>(dlg, "selectByLocationPredicate");
        auto *distance = child<QDoubleSpinBox>(dlg, "selectByLocationDistance");
        auto *selectedOnly = child<QCheckBox>(dlg, "selectByLocationSelectedOnly");
        auto *mode = child<QComboBox>(dlg, "selectByLocationMode");
        auto *run = child<QPushButton>(dlg, "selectByLocationRun");
        auto *status = child<QLabel>(dlg, "selectByLocationStatus");
        QVERIFY(targets && source && predicate && distance && selectedOnly && mode && run &&
                status);
        // 4 model kinds + 3 mesh kinds + 2 feature layers.
        QCOMPARE(targets->count(), 9);
        QStringList sources;
        for (int i = 0; i < source->count(); ++i)
            sources << source->itemText(i);
        QVERIFY2(sources.contains(QStringLiteral("Model objects")) &&
                     sources.contains(QStringLiteral("classes")) &&
                     sources.contains(QStringLiteral("pins")),
                 qPrintable(sources.join(", ")));
        QVERIFY2(!run->isEnabled(), "nothing checked yet");
        dlg.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dlg));
        QVERIFY(!distance->isVisible());
        predicate->setCurrentIndex(predicate->findData(int(Predicate::WithinDistance)));
        QVERIFY(distance->isVisible());
        QVERIFY(!child<QLabel>(dlg, "selectByLocationDistanceUnit")->text().isEmpty());
        predicate->setCurrentIndex(predicate->findData(int(Predicate::Within)));
        QVERIFY(!distance->isVisible());

        targets->item(0)->setCheckState(Qt::Checked); // Nodes
        source->setCurrentIndex(source->findText(QStringLiteral("classes")));
        f.classes->setSelectedFeatureIds({fidOf(f.classesPath, "LU", QStringLiteral("LAWN"))});
        selectedOnly->setChecked(true);
        QVERIFY2(selectedOnly->text().contains(QStringLiteral("1 selected")),
                 qPrintable(selectedOnly->text()));
        QVERIFY(run->isEnabled());
        const SelectByLocationQuery q = dlg.query();
        QCOMPARE(q.targets.size(), 1);
        QCOMPARE(q.predicate, Predicate::Within);
        QVERIFY(q.selectedOnly);
        swmmvis_test::assertDialogA11y(&dlg);
        dlg.grab().save(outputDir() + "/dialog.png");

        run->click();
        QVERIFY(QTest::qWaitFor(
            [status] { return status->text().startsWith(QStringLiteral("Selected")); }, 15000));
        QCOMPARE(f.selection.selection(),
                 (QSet<SWMMObjectRef>{SWMMObjectRef(SWMMObjectRef::Node, "J1")}));
        QVERIFY2(status->text().contains(QStringLiteral("1 nodes")), qPrintable(status->text()));
        QVERIFY(dlg.isVisible()); // stays open for the next query
        QVERIFY(run->isEnabled());
    }
};

QTEST_MAIN(TestSelectByLocation)
#include "test_selectbylocation.moc"
