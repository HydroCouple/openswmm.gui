/**
 * @file      test_meshattributeassigndialog.cpp
 * @brief     Tests for the Assign 2D Cell Data dialog (MeshAttributeAssignDialog).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Gates for the 2026-12-01 redesign (workplans/ASSIGN_2D_CELL_DATA_REDESIGN_2026-12-01.md):
 *
 *  - **Order.** Source comes first, then what to assign, then sampling and scope.
 *  - **Unmatched keys are an explicit choice.** Row 0 of the lookup table offers
 *    "Leave unchanged" ahead of "None (no infiltration)" and the methods; class
 *    rows offer None but never "Leave unchanged".
 *  - **Parameter columns follow the method.** One method across the table names the
 *    columns after it and hides the slots it does not read; mixed methods fall back
 *    to ordinal headers.
 *  - **A None row reaches the mesh.** The discriminating gate: before the redesign the
 *    worker dropped every cell whose row was None and reported it as "no data", so
 *    choosing None for a class or for unmatched keys silently did nothing.
 *
 * Widgets are reached by objectName only; no accessors are added to the dialog for the
 * test's benefit. Fixtures are written under SWMMVIS_MESH_ASSIGN_TEST_OUTPUT (default
 * tests/gui/data/output_meshattributeassign) so they can be reviewed after a run.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "assignment/meshassignmentsampling.h"
#include "layers/gisvectorlayer.h"
#include "layers/swmm2dmeshlayer.h"
#include "map/mapcanvas.h"
#include "mesh/meshinfil.h"
#include "mesh/meshresult.h"
#include "ui/dialogs/meshattributeassigndialog.h"

#include "dialog_a11y_checks.h"

#include <gdal_priv.h>
#include <ogr_geometry.h>
#include <ogrsf_frmts.h>

#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QGroupBox>
#include <QLabel>
#include <QLayout>
#include <QPushButton>
#include <QRadioButton>
#include <QStandardItemModel>
#include <QTableWidget>
#include <QtTest>

using namespace mesh;
using openswmmvis::ui::MeshAttributeAssignDialog;
using S = openswmmvis::assignment::MeshAssignmentSampling;

namespace
{

// Lookup-table column layout, as the dialog lays it out.
constexpr int kColKey1 = 0;
constexpr int kColMethod = 2;
constexpr int kColP0 = 3;

/** Reviewable output folder for the current test function. */
QString outputDir()
{
    const QString dir =
        qEnvironmentVariable("SWMMVIS_MESH_ASSIGN_TEST_OUTPUT",
                             QDir::currentPath() + "/tests/gui/data/output_meshattributeassign") +
        "/" + QString::fromLatin1(QTest::currentTestFunction());
    QDir().mkpath(dir);
    return dir;
}

/** Four triangles over x 0..20, y 0..10 (two per 10 m square). Centroids:
 *  0 (6.7, 3.3)   1 (3.3, 6.7)   2 (16.7, 3.3)   3 (13.3, 6.7). */
MeshResult makeMesh()
{
    MeshResult m;
    for (int x = 0; x <= 2; ++x) {
        MeshVertex b;
        b.xy = QPointF(double(x) * 10.0, 0.0);
        b.z = 10.0;
        m.vertices.append(b);
        MeshVertex t;
        t.xy = QPointF(double(x) * 10.0, 10.0);
        t.z = 10.0;
        m.vertices.append(t);
    }
    for (int x = 0; x < 2; ++x) {
        const int b0 = x * 2, t0 = x * 2 + 1, b1 = (x + 1) * 2, t1 = (x + 1) * 2 + 1;
        MeshTriangle a;
        a.v0 = b0;
        a.v1 = b1;
        a.v2 = t1;
        a.mannings = 0.03;
        MeshTriangle c;
        c.v0 = b0;
        c.v1 = t1;
        c.v2 = t0;
        c.mannings = 0.03;
        m.triangles.append(a);
        m.triangles.append(c);
    }
    m.ok = true;
    return m;
}

/** Land-use polygons: LAWN over x < 10, ROAD over x >= 10 below y = 5, WATER above it.
 *  Cells 0 and 1 are LAWN, cell 2 ROAD, cell 3 WATER — a key no table row lists. */
QString writeClasses(const QString &path)
{
    QFile::remove(path);
    auto *ds = GetGDALDriverManager()->GetDriverByName("GPKG")->Create(path.toUtf8().constData(), 0,
                                                                       0, 0, GDT_Unknown, nullptr);
    if (!ds)
        return {};
    // No CRS on either side: the mesh carries none, so the worker samples in
    // source coordinates.
    auto *layer = ds->CreateLayer("classes", nullptr, wkbPolygon, nullptr);
    OGRFieldDefn lu("LU", OFTString);
    layer->CreateField(&lu);
    const auto add = [&](const char *wkt, const char *use) {
        OGRFeature f(layer->GetLayerDefn());
        f.SetField("LU", use);
        OGRGeometry *g = nullptr;
        OGRGeometryFactory::createFromWkt(wkt, nullptr, &g);
        f.SetGeometryDirectly(g);
        return layer->CreateFeature(&f) == OGRERR_NONE;
    };
    const bool ok = add("POLYGON ((0 0, 10 0, 10 10, 0 10, 0 0))", "LAWN") &&
                    add("POLYGON ((10 0, 20 0, 20 5, 10 5, 10 0))", "ROAD") &&
                    add("POLYGON ((10 5, 20 5, 20 10, 10 10, 10 5))", "WATER");
    GDALClose(ds);
    return ok ? path : QString();
}

/** A Horton row: f0 3, fmin 0.5, decay 4.14, dry time 7, Fmax 0. */
InfilRow hortonRow()
{
    InfilRow r;
    r.method = InfilMethod::Horton;
    r.p[0] = 3.0;
    r.p[1] = 0.5;
    r.p[2] = 4.14;
    r.p[3] = 7.0;
    r.p[4] = 0.0;
    return r;
}

template <typename T> T *child(QWidget &root, const char *name)
{
    return root.findChild<T *>(QLatin1String(name));
}

QComboBox *methodCombo(QTableWidget *table, int row)
{
    return qobject_cast<QComboBox *>(table->cellWidget(row, kColMethod));
}

/** Render the dialog as the user would see it, for review beside the test output. */
void snapshot(QDialog &dlg, const char *name)
{
    dlg.show();
    QTest::qWait(50);
    dlg.grab().save(outputDir() + QLatin1Char('/') + QLatin1String(name) + QLatin1String(".png"));
}

bool itemEnabled(QComboBox *combo, int data)
{
    auto *model = qobject_cast<QStandardItemModel *>(combo->model());
    const int row = combo->findData(data);
    return model && row >= 0 && (model->item(row)->flags() & Qt::ItemIsEnabled);
}

/** Mesh layer plus a canvas carrying the land-use layer the dialog samples. */
struct Fixture {
    SWMM2DMeshLayer mesh{makeMesh(), QStringLiteral("assign-dialog.2dm")};
    MapCanvas canvas;
    GISVectorLayer *classes = nullptr;
    QString path;

    bool open()
    {
        path = writeClasses(outputDir() + "/classes.gpkg");
        if (path.isEmpty())
            return false;
        classes = new GISVectorLayer(path, QStringLiteral("classes"));
        canvas.addLayer(classes, false);
        return classes->fieldNames().contains(QStringLiteral("LU"));
    }
    ~Fixture()
    {
        if (classes) {
            canvas.takeLayer(canvas.layers().indexOf(classes), false);
            delete classes;
        }
    }
};

/** Put the dialog in classified mode over the fixture's LU field with the rows
 *  LAWN → Horton and ROAD → None; row 0 (unmatched keys) is set by the caller. */
void configureClassified(MeshAttributeAssignDialog &dlg, InfilMethod unmatched,
                         bool unmatchedUnchanged)
{
    auto *mode = child<QComboBox>(dlg, "meshAssignMode");
    QVERIFY(mode);
    mode->setCurrentIndex(mode->findData(int(S::Mode::ClassifiedInfil)));
    child<QRadioButton>(dlg, "meshAssignSourceVector")->setChecked(true);

    auto *key = child<QComboBox>(dlg, "meshAssignKey1Field");
    QVERIFY(key);
    QVERIFY2(key->findText(QStringLiteral("LU")) >= 0, "the LU field was not offered as a key");
    key->setCurrentIndex(key->findText(QStringLiteral("LU")));

    auto *table = child<QTableWidget>(dlg, "meshAssignLookupTable");
    QVERIFY(table);
    QCOMPARE(table->rowCount(), 2); // unmatched keys + one empty class row

    // Row 0: what unmatched keys receive.
    QComboBox *fallback = methodCombo(table, 0);
    QVERIFY(fallback);
    fallback->setCurrentIndex(unmatchedUnchanged ? 0 : fallback->findData(int(unmatched)));

    // Row 1: LAWN → Horton.
    table->item(1, kColKey1)->setText(QStringLiteral("LAWN"));
    methodCombo(table, 1)->setCurrentIndex(
        methodCombo(table, 1)->findData(int(InfilMethod::Horton)));
    const InfilRow h = hortonRow();
    for (int slot = 0; slot < kInfilMaxParams; ++slot)
        table->item(1, kColP0 + slot)->setText(QString::number(h.p[slot]));

    // Row 2: ROAD → None (no infiltration).
    child<QPushButton>(dlg, "meshAssignLookupAdd")->click();
    QCOMPARE(table->rowCount(), 3);
    table->item(2, kColKey1)->setText(QStringLiteral("ROAD"));
    methodCombo(table, 2)->setCurrentIndex(methodCombo(table, 2)->findData(int(InfilMethod::None)));

    QVERIFY2(child<QPushButton>(dlg, "meshAssignApply")->isEnabled(),
             qPrintable(child<QLabel>(dlg, "meshAssignStatus")->text()));
}

} // namespace

class TestMeshAttributeAssignDialog : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase() { GDALAllRegister(); }

    /*! Source → Assign → Sampling → Apply to, top to bottom. */
    void layout_sourceGroupComesFirst()
    {
        SWMM2DMeshLayer mesh(makeMesh(), QString());
        MeshAttributeAssignDialog dlg(&mesh, nullptr, nullptr, S::Source::Raster,
                                      QStringLiteral("m"));
        QLayout *outer = dlg.layout();
        QVERIFY(outer);
        const int source = outer->indexOf(child<QGroupBox>(dlg, "meshAssignSourceGroup"));
        const int assign = outer->indexOf(child<QGroupBox>(dlg, "meshAssignAssignGroup"));
        const int sampling = outer->indexOf(child<QGroupBox>(dlg, "meshAssignSamplingGroup"));
        const int scope = outer->indexOf(child<QGroupBox>(dlg, "meshAssignScopeGroup"));
        QVERIFY(source >= 0 && assign >= 0 && sampling >= 0 && scope >= 0);
        QVERIFY2(source < assign, "the Source group must come before what is assigned");
        QVERIFY2(assign < sampling, "sampling follows the assignment choice");
        QVERIFY2(sampling < scope, "scope is the last choice");
        snapshot(dlg, "one_parameter_raster");
    }

    /*! Row 0 says what unmatched keys receive; class rows cannot "leave unchanged". */
    void fallbackRow_offersLeaveUnchangedThenNone()
    {
        SWMM2DMeshLayer mesh(makeMesh(), QString());
        MeshAttributeAssignDialog dlg(&mesh, nullptr, nullptr, S::Source::Vector,
                                      QStringLiteral("m"));
        auto *mode = child<QComboBox>(dlg, "meshAssignMode");
        mode->setCurrentIndex(mode->findData(int(S::Mode::ClassifiedInfil)));
        auto *table = child<QTableWidget>(dlg, "meshAssignLookupTable");
        QVERIFY(table);
        QCOMPARE(table->rowCount(), 2);

        QComboBox *fallback = methodCombo(table, 0);
        QVERIFY(fallback);
        QCOMPARE(fallback->itemText(0), QStringLiteral("Leave unchanged"));
        QVERIFY2(!fallback->itemData(0).isValid(), "'Leave unchanged' carries no method");
        QCOMPARE(fallback->itemData(1).toInt(), int(InfilMethod::None));
        QCOMPARE(fallback->itemText(1), QStringLiteral("None (no infiltration)"));
        QCOMPARE(fallback->count(), 1 + int(InfilMethod::Constant) - int(InfilMethod::None) + 1);
        QCOMPARE(fallback->currentIndex(), 0); // leave unchanged by default

        QComboBox *classRow = methodCombo(table, 1);
        QVERIFY(classRow);
        QCOMPARE(classRow->itemData(0).toInt(), int(InfilMethod::None));
        QCOMPARE(classRow->count(), int(InfilMethod::Constant) - int(InfilMethod::None) + 1);
        QCOMPARE(classRow->findText(QStringLiteral("Leave unchanged")), -1);
    }

    /*! One method names the parameter columns and hides the slots it does not read;
     *  mixed methods fall back to ordinal headers with every column any row uses. */
    void lookupHeaders_followTheMethodInUse()
    {
        SWMM2DMeshLayer mesh(makeMesh(), QString());
        MeshAttributeAssignDialog dlg(&mesh, nullptr, nullptr, S::Source::Vector,
                                      QStringLiteral("m"));
        auto *mode = child<QComboBox>(dlg, "meshAssignMode");
        mode->setCurrentIndex(mode->findData(int(S::Mode::ClassifiedInfil)));
        auto *table = child<QTableWidget>(dlg, "meshAssignLookupTable");
        QVERIFY(table);
        // Long labels are broken onto two lines so five named columns fit.
        const auto header = [table](int slot) {
            return table->horizontalHeaderItem(kColP0 + slot)
                ->text()
                .replace(QLatin1Char('\n'), QLatin1Char(' '));
        };

        // Nothing chosen yet: no parameter has a meaning, so no column shows.
        for (int slot = 0; slot < kInfilMaxParams; ++slot)
            QVERIFY2(table->isColumnHidden(kColP0 + slot), "no method, no parameter columns");

        QComboBox *row1 = methodCombo(table, 1);
        row1->setCurrentIndex(row1->findData(int(InfilMethod::Horton)));
        for (int slot = 0; slot < kInfilMaxParams; ++slot) {
            QVERIFY(!table->isColumnHidden(kColP0 + slot));
            QCOMPARE(header(slot), infilParamLabel(InfilMethod::Horton, slot));
        }
        QCOMPARE(header(0), QStringLiteral("Max. Infil. Rate (f0)"));

        row1->setCurrentIndex(row1->findData(int(InfilMethod::CurveNumber)));
        QCOMPARE(header(0), QStringLiteral("Curve Number (CN)"));
        QCOMPARE(header(2), QStringLiteral("Drying Time (days)"));
        QVERIFY(!table->isColumnHidden(kColP0 + 0));
        QVERIFY2(table->isColumnHidden(kColP0 + 1), "Curve Number's middle column is a no-op");
        QVERIFY(!table->isColumnHidden(kColP0 + 2));
        QVERIFY(table->isColumnHidden(kColP0 + 3));
        QVERIFY(table->isColumnHidden(kColP0 + 4));
        // Empty cells hint at their own row's parameter name.
        QCOMPARE(table->item(1, kColP0)->data(Qt::UserRole).toString(),
                 QStringLiteral("Curve Number (CN)"));
        QCOMPARE(table->item(1, kColP0 + 1)->text(), QStringLiteral("—"));

        // A new class row starts with the previous row's method …
        child<QPushButton>(dlg, "meshAssignLookupAdd")->click();
        QCOMPARE(table->rowCount(), 3);
        QComboBox *row2 = methodCombo(table, 2);
        QCOMPARE(row2->currentData().toInt(), int(InfilMethod::CurveNumber));
        // … and switching it to Horton makes the table mixed.
        row2->setCurrentIndex(row2->findData(int(InfilMethod::Horton)));
        QCOMPARE(header(0), QStringLiteral("Parameter 1"));
        QCOMPARE(header(4), QStringLiteral("Parameter 5"));
        for (int slot = 0; slot < kInfilMaxParams; ++slot)
            QVERIFY(!table->isColumnHidden(kColP0 + slot)); // Horton reads every slot
        const QString tip = table->horizontalHeaderItem(kColP0)->toolTip();
        QVERIFY2(tip.contains(QStringLiteral("Horton")) &&
                     tip.contains(QStringLiteral("Curve Number")),
                 qPrintable(tip));
        QCOMPARE(table->item(2, kColP0 + 1)->data(Qt::UserRole).toString(),
                 QStringLiteral("Min. Infil. Rate (fmin)"));
    }

    /*! Natural neighbor needs a vector source and a numeric target; the area-weighted
     *  mean is not offered for class keys. A disabled current choice reverts to centroid. */
    void sampling_choicesFollowSourceAndMode()
    {
        SWMM2DMeshLayer mesh(makeMesh(), QString());
        MeshAttributeAssignDialog dlg(&mesh, nullptr, nullptr, S::Source::Raster,
                                      QStringLiteral("m"));
        auto *sampling = child<QComboBox>(dlg, "meshAssignSampling");
        QVERIFY(sampling);
        QVERIFY(!itemEnabled(sampling, int(S::Sampling::NaturalNeighbour)));
        QVERIFY(itemEnabled(sampling, int(S::Sampling::AreaWeightedMean)));

        child<QRadioButton>(dlg, "meshAssignSourceVector")->setChecked(true);
        QVERIFY(itemEnabled(sampling, int(S::Sampling::NaturalNeighbour)));
        sampling->setCurrentIndex(sampling->findData(int(S::Sampling::AreaWeightedMean)));

        auto *mode = child<QComboBox>(dlg, "meshAssignMode");
        mode->setCurrentIndex(mode->findData(int(S::Mode::ClassifiedInfil)));
        QVERIFY(!itemEnabled(sampling, int(S::Sampling::NaturalNeighbour)));
        QVERIFY(!itemEnabled(sampling, int(S::Sampling::AreaWeightedMean)));
        QCOMPARE(sampling->currentData().toInt(), int(S::Sampling::Centroid));
        QVERIFY(itemEnabled(sampling, int(S::Sampling::Majority)));

        // Back to a numeric mode on a raster: the mean returns, natural neighbor stays off.
        mode->setCurrentIndex(mode->findData(int(S::Mode::SingleNumeric)));
        child<QRadioButton>(dlg, "meshAssignSourceRaster")->setChecked(true);
        QVERIFY(itemEnabled(sampling, int(S::Sampling::AreaWeightedMean)));
        QVERIFY(!itemEnabled(sampling, int(S::Sampling::NaturalNeighbour)));
    }

    void a11y_sweep()
    {
        SWMM2DMeshLayer mesh(makeMesh(), QString());
        MeshAttributeAssignDialog dlg(&mesh, nullptr, nullptr, S::Source::Vector,
                                      QStringLiteral("m"));
        swmmvis_test::assertDialogA11y(&dlg);
    }

    /*! The worker contract behind the dialog: a None row is an assignment, and an
     *  unmatched cell follows the table's applyFallback flag. */
    void worker_unmatchedCellsFollowApplyFallback()
    {
        const QString path = writeClasses(outputDir() + "/classes.gpkg");
        QVERIFY(!path.isEmpty());

        S::Job job;
        job.mode = S::Mode::ClassifiedInfil;
        job.source = S::Source::Vector;
        job.sampling = S::Sampling::Centroid;
        job.triangles = {0, 1, 2, 3};
        job.centroids = {{20.0 / 3.0, 10.0 / 3.0},
                         {10.0 / 3.0, 20.0 / 3.0},
                         {50.0 / 3.0, 10.0 / 3.0},
                         {40.0 / 3.0, 20.0 / 3.0}};
        job.vectorPath = path;
        job.vectorLayerName = QStringLiteral("classes");
        job.keyField1 = QStringLiteral("LU");
        job.table.entries.append({QStringLiteral("LAWN"), QString(), hortonRow()});
        job.table.entries.append({QStringLiteral("ROAD"), QString(), InfilRow{}}); // None
        job.table.fallback = InfilRow{};                                           // None
        job.table.applyFallback = false;

        S::SampleResult r = openswmmvis::assignment::sampleMeshAssignment(job);
        QVERIFY2(r.error.isEmpty(), qPrintable(r.error));
        QCOMPARE(r.triangles, QVector<int>({0, 1, 2}));
        QCOMPARE(r.rows.size(), 3);
        QCOMPARE(r.rows[0].method, InfilMethod::Horton);
        QVERIFY2(r.rows[2].isNone(), "ROAD → None is an assignment, not a skip");
        QCOMPARE(r.unmatchedKeys, 1); // WATER
        QCOMPARE(r.skippedNoData, 0); // None rows are no longer reported as no data

        job.table.applyFallback = true;
        r = openswmmvis::assignment::sampleMeshAssignment(job);
        QVERIFY2(r.error.isEmpty(), qPrintable(r.error));
        QCOMPARE(r.triangles, QVector<int>({0, 1, 2, 3}));
        QVERIFY2(r.rows[3].isNone(), "the unmatched WATER cell receives the None fallback");
        QCOMPARE(r.unmatchedKeys, 1);
    }

    /*! Apply with "None (no infiltration)" for unmatched keys: ROAD and the unmatched
     *  WATER cell both end up carrying an explicit NONE override. */
    void apply_noneRowsReachTheMeshAsExplicitOverrides()
    {
        Fixture f;
        QVERIFY(f.open());
        MeshAttributeAssignDialog dlg(&f.mesh, &f.canvas, nullptr, S::Source::Vector,
                                      QStringLiteral("m"));
        configureClassified(dlg, InfilMethod::None, false);
        if (QTest::currentTestFailed())
            return;
        snapshot(dlg, "infiltration_by_class_vector");

        child<QPushButton>(dlg, "meshAssignApply")->click();
        QVERIFY2(QTest::qWaitFor([&f] { return f.mesh.mesh().infilOverrides.size() == 4; }, 15000),
                 qPrintable(QStringLiteral("overrides after apply: %1 — %2")
                                .arg(f.mesh.mesh().infilOverrides.size())
                                .arg(child<QLabel>(dlg, "meshAssignStatus")->text())));

        const MeshResult &m = f.mesh.mesh();
        for (int cell : {0, 1}) {
            const ResolvedInfil r = resolveInfil(m, cell);
            QVERIFY(r.isOverride());
            QCOMPARE(r.row.method, InfilMethod::Horton);
            QCOMPARE(r.row.p[0], 3.0);
            QCOMPARE(r.row.p[2], 4.14);
        }
        const ResolvedInfil road = resolveInfil(m, 2);
        QVERIFY2(road.isOverride() && road.row.isNone(), "ROAD → explicit NONE override");
        const ResolvedInfil water = resolveInfil(m, 3);
        QVERIFY2(water.isOverride() && water.row.isNone(),
                 "unmatched WATER → the None unmatched-keys row, as an explicit override");
        QCOMPARE(f.canvas.undoStack()->count(), 1); // one Ctrl+Z for the whole assignment
    }

    /*! "Leave unchanged" for unmatched keys: the WATER cell is not touched, the preview
     *  says so, and the two listed classes are still written. */
    void apply_leaveUnchangedSkipsUnmatchedCells()
    {
        Fixture f;
        QVERIFY(f.open());
        MeshAttributeAssignDialog dlg(&f.mesh, &f.canvas, nullptr, S::Source::Vector,
                                      QStringLiteral("m"));
        configureClassified(dlg, InfilMethod::None, true);
        if (QTest::currentTestFailed())
            return;

        auto *preview = child<QPushButton>(dlg, "meshAssignPreview");
        preview->click();
        QVERIFY(QTest::qWaitFor([preview] { return preview->isEnabled(); }, 15000));
        const QString status = child<QLabel>(dlg, "meshAssignStatus")->text();
        QVERIFY2(status.contains(QStringLiteral("3 of 4 cells")) &&
                     status.contains(QStringLiteral("left unchanged")),
                 qPrintable(status));
        QVERIFY(f.mesh.mesh().infilOverrides.isEmpty()); // preview writes nothing

        child<QPushButton>(dlg, "meshAssignApply")->click();
        QVERIFY2(QTest::qWaitFor([&f] { return f.mesh.mesh().infilOverrides.size() == 3; }, 15000),
                 qPrintable(child<QLabel>(dlg, "meshAssignStatus")->text()));
        const MeshResult &m = f.mesh.mesh();
        QVERIFY2(!m.infilOverrides.contains(3), "the unmatched WATER cell was left alone");
        QVERIFY(resolveInfil(m, 2).row.isNone());
        QCOMPARE(resolveInfil(m, 0).row.method, InfilMethod::Horton);
    }
};

QTEST_MAIN(TestMeshAttributeAssignDialog)
#include "test_meshattributeassigndialog.moc"
