/**
 * @file      test_meshrows.cpp
 * @brief     Mesh style rows, Phase 3 (workplans/MESH_STYLE_ROWS_2026-12-03.md): the mesh layer
 *            owns any number of cell / edge / vertex rows (added, removed, grouped, saved and
 *            restored by id), the first rows keep the legacy ids the rules and the attribute
 *            table pin, and a pre-row project's band and isoline sublayers fold into the first
 *            cell row's displays. Reviewable output lands in tests/gui/data/output_meshrows/.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "layers/swmm2dmeshlayer.h"
#include "mesh/meshresult.h"
#include "render/isublayerhost.h"
#include "render/rule.h"
#include "render/rulelist.h"
#include "render/sublayers/contourbandsublayer.h"
#include "render/sublayers/couplednodesublayer.h"
#include "render/sublayers/isolinesublayer.h"
#include "render/sublayers/meshbcsublayer.h"
#include "render/sublayers/meshedgesublayer.h"
#include "render/sublayers/meshfillsublayer.h"
#include "render/sublayers/meshnodesublayer.h"
#include "render/symbolstyleadapter.h"
#include "ui/dialogs/ilayerstylesubject.h"
#include "ui/dialogs/layerstyledialog.h"
#include "ui/dialogs/swmm2dmeshstylepanel.h"
#include "ui/widgets/classificationeditor.h"
#include "ui/widgets/colorbutton.h"
#include "ui/widgets/meshcategoryclasseditor.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include <QSignalSpy>
#include <QStandardItemModel>
#include <QTabWidget>
#include <QTreeView>
#include <QUndoStack>
#include <QtTest>

#include <cmath>
#include <memory>

using namespace OpenSWMM::Render;
using openswmmvis::ui::ClassificationEditor;
using openswmmvis::ui::ColorButton;
using openswmmvis::ui::LayerStyleDialog;
using openswmmvis::ui::MeshCategoryClassEditor;
using openswmmvis::ui::Swmm2DMeshStylePanel;

namespace
{

QString outputDir()
{
    QString dir = qEnvironmentVariable("SWMMVIS_MESH_ROWS_OUTPUT");
    if (dir.isEmpty())
        dir = QDir::current().filePath(QStringLiteral("output_meshrows"));
    QDir().mkpath(dir);
    return dir;
}

QString dataDir()
{
    QString dir = qEnvironmentVariable("SWMMVIS_MESH_ROWS_DATA");
    if (dir.isEmpty())
        dir = QDir::current().filePath(QStringLiteral("meshrows"));
    return dir;
}

/** @brief Four flat triangles over 0..2 × 0..1 with Manning's n 0.01, 0.02, 0.03, 0.10;
 *  the left pair tagged LAWN, the right pair PAD. */
mesh::MeshResult stripMesh()
{
    mesh::MeshResult mesh;
    for (const QPointF &p : {QPointF(0, 0), QPointF(1, 0), QPointF(2, 0), QPointF(0, 1),
                             QPointF(1, 1), QPointF(2, 1)}) {
        mesh::MeshVertex v;
        v.xy = p;
        v.z = 5.0 + p.x();
        mesh.vertices.append(v);
    }
    const int tris[4][3] = {{0, 1, 4}, {0, 4, 3}, {1, 2, 5}, {1, 5, 4}};
    const double n[4] = {.01, .02, .03, .10};
    for (int i = 0; i < 4; ++i) {
        mesh::MeshTriangle t;
        t.v0 = tris[i][0];
        t.v1 = tris[i][1];
        t.v2 = tris[i][2];
        t.mannings = n[i];
        t.tag = i < 2 ? QStringLiteral("LAWN") : QStringLiteral("PAD");
        mesh.triangles.append(t);
    }
    mesh.ok = true;
    return mesh;
}

QStringList ids(const SWMM2DMeshLayer &layer)
{
    QStringList out;
    for (const auto *sub : layer.sublayers())
        out << sub->id();
    return out;
}

Rule *ruleNamed(RuleList *rules, const QString &name)
{
    for (int i = 0; rules && i < rules->count(); ++i)
        if (rules->at(i)->name() == name)
            return rules->at(i);
    return nullptr;
}

void writeJson(const QString &name, const QJsonObject &obj)
{
    QFile f(QDir(outputDir()).filePath(name));
    QVERIFY2(f.open(QIODevice::WriteOnly | QIODevice::Truncate), qPrintable(f.errorString()));
    f.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
}

template <class T> T *child(QWidget &w, const char *name)
{
    return w.findChild<T *>(QLatin1String(name));
}
/** @return The panel's row-tree model. */
QStandardItemModel *rowModel(QWidget &panel)
{
    auto *tree = panel.findChild<QTreeView *>("meshRowList");
    return tree ? qobject_cast<QStandardItemModel *>(tree->model()) : nullptr;
}
/** @return The item with id @p id at any level, or null. */
QStandardItem *itemWithId(QStandardItemModel *model, const QString &id)
{
    if (!model || model->rowCount() == 0)
        return nullptr;
    const auto hits = model->match(model->index(0, 0), Qt::UserRole, id, 1,
                                   Qt::MatchExactly | Qt::MatchRecursive);
    return hits.isEmpty() ? nullptr : model->itemFromIndex(hits.first());
}
/** @return The id of the selected tree item. */
QString currentId(QWidget &panel)
{
    auto *tree = panel.findChild<QTreeView *>("meshRowList");
    return tree ? tree->currentIndex().data(Qt::UserRole).toString() : QString();
}
/** @return The object name of the shown display tab, or empty. */
QString currentTab(QWidget &panel)
{
    auto *tabs = panel.findChild<QTabWidget *>("meshRowDisplayTabs");
    return tabs && tabs->currentWidget() ? tabs->currentWidget()->objectName() : QString();
}
/** @return The ids under heading @p group that are rows (not offers), in list order. */
QStringList listedRows(QStandardItemModel *model, int group)
{
    QStringList out;
    auto *heading = model->item(group);
    for (int r = 0; heading && r < heading->rowCount(); ++r)
        if (const QString id = heading->child(r)->data(Qt::UserRole).toString();
            !id.startsWith(QLatin1String("offer:")))
            out << id;
    return out;
}

} // namespace

class TestMeshRows : public QObject
{
    Q_OBJECT

private slots:
    /** @brief The constructor seeds the eight fixed and legacy rows in paint order; new rows get
     *  prefixed ids, go on top of their kind and report their heading. */
    void addRowsPerKind_idsPrefixedAndGrouped()
    {
        SWMM2DMeshLayer layer(stripMesh(), QStringLiteral("rows.2dm"));
        QCOMPARE(ids(layer), (QStringList{"mesh.fill", "mesh.edges", "mesh.bc", "mesh.vertices",
                                          "mesh.coupledNodes", "mesh.coupledCells",
                                          "mesh.roofCells",
                                          "mesh.groundwaterMarkers"}));
        QCOMPARE(layer.sublayerGroups(), (QStringList{"Vertices", "Edges", "Cells"}));
        QCOMPARE(layer.sublayerGroup(layer.meshFillSublayer()), 2);
        QCOMPARE(layer.sublayerGroup(layer.meshEdgeSublayer()), 1);
        QCOMPARE(layer.sublayerGroup(layer.meshNodeSublayer()), 0);
        QCOMPARE(layer.sublayerGroup(layer.meshBcSublayer()), -1);
        QCOMPARE(layer.sublayerGroup(layer.coupledNodeSublayer()), -1);

        QSignalSpy rowsChanged(&layer, &SWMM2DMeshLayer::meshSublayersChanged);
        QSignalSpy children(&layer, &OpenSWMMVisLayer::childrenChanged);
        auto *mannings = layer.addCellSublayer("mannings");
        QVERIFY(mannings);
        QVERIFY2(mannings->id().startsWith("mesh.cell."), qPrintable(mannings->id()));
        QCOMPARE(mannings->fillStyle()->colorByAttributeKey(), QByteArray("mannings"));
        QCOMPARE(mannings->fillStyle()->scheme().rampName(), QStringLiteral("Viridis"));
        QVERIFY(!mannings->fillStyle()->colorsByElevation());
        // On top of the cell rows: right above the legacy fill, below the wireframe.
        QCOMPARE(layer.sublayers().indexOf(mannings), 1);
        QCOMPARE(layer.sublayerGroup(mannings), 2);
        QCOMPARE(rowsChanged.count(), 1);
        QCOMPARE(children.count(), 1);

        auto *tag = layer.addCellSublayer("tag");
        QVERIFY(tag && tag->fillStyle()->colorsByCategory());
        QCOMPARE(layer.sublayers().indexOf(tag), 2); // above mannings
        QCOMPARE(layer.cellRows().size(), 3);
        QCOMPARE(layer.meshFillSublayer()->id(), QStringLiteral("mesh.fill")); // the first row

        auto *conveyance = layer.addEdgeSublayer("conveyance");
        QVERIFY(conveyance);
        QVERIFY(conveyance->id().startsWith("mesh.edge."));
        QCOMPARE(conveyance->edgeStyle()->colorByAttributeKey(), QByteArray("conveyance"));
        QCOMPARE(layer.sublayers().indexOf(conveyance),
                 layer.sublayers().indexOf(layer.meshEdgeSublayer()) + 1);
        QVERIFY(layer.sublayers().indexOf(conveyance) <
                layer.sublayers().indexOf(layer.meshBcSublayer()));
        QCOMPARE(layer.sublayerGroup(conveyance), 1);

        auto *z = layer.addVertexSublayer("z");
        QVERIFY(z);
        QVERIFY(z->id().startsWith("mesh.vertex."));
        QCOMPARE(layer.sublayers().indexOf(z),
                 layer.sublayers().indexOf(layer.meshNodeSublayer()) + 1);
        QVERIFY(layer.sublayers().indexOf(z) <
                layer.sublayers().indexOf(layer.coupledNodeSublayer()));
        QCOMPARE(layer.vertexRows().size(), 2);
        QCOMPARE(layer.edgeRows().size(), 2);

        // A duplicate id is refused; a requested id is honored.
        QVERIFY(!layer.addCellSublayer("Area", mannings->id()));
        auto *named = layer.addCellSublayer("Area", QStringLiteral("mesh.cell.custom"));
        QVERIFY(named);
        QCOMPARE(named->id(), QStringLiteral("mesh.cell.custom"));
        QCOMPARE(rowsChanged.count(), 5);

        // Every row is a style subject (dialog Cancel / undo cover it).
        const auto subjects = layer.styleSubjects();
        QCOMPARE(int(subjects.size()), layer.sublayers().size() + 1);
    }

    /** @brief The legacy first rows are removable like any row; the fixed rows refuse; the
     *  first-row accessors follow the paint order. */
    void removeLegacyRowAllowed_fixedRowsRefused_firstRowAccessorsFollowOrder()
    {
        SWMM2DMeshLayer layer(stripMesh(), QStringLiteral("remove.2dm"));
        auto *mannings = layer.addCellSublayer("mannings");
        QVERIFY(mannings);
        QCOMPARE(layer.meshFillSublayer()->id(), QStringLiteral("mesh.fill"));

        QSignalSpy rowsChanged(&layer, &SWMM2DMeshLayer::meshSublayersChanged);
        QVERIFY(!layer.removeMeshSublayer(QStringLiteral("mesh.bc")));
        QVERIFY(!layer.removeMeshSublayer(QStringLiteral("mesh.coupledNodes")));
        QVERIFY(!layer.removeMeshSublayer(QStringLiteral("mesh.coupledCells")));
        QVERIFY(!layer.removeMeshSublayer(QStringLiteral("mesh.groundwaterMarkers")));
        QVERIFY(!layer.removeMeshSublayer(QStringLiteral("mesh.nothing")));
        QCOMPARE(rowsChanged.count(), 0);

        QVERIFY(layer.removeMeshSublayer(QStringLiteral("mesh.fill")));
        QCOMPARE(rowsChanged.count(), 1);
        QCOMPARE(layer.meshFillSublayer(), mannings); // the next cell row is now the first
        QCOMPARE(layer.cellRows().size(), 1);
        QVERIFY(!ISublayerHost::findSublayer(layer, QStringLiteral("mesh.fill")));

        // Moving a row below another makes it the first row.
        auto *area = layer.addCellSublayer("Area");
        QVERIFY(area);
        QVERIFY(layer.moveSublayer(layer.sublayers().indexOf(area), 0));
        QCOMPARE(layer.meshFillSublayer(), area);

        // Without any cell row the compat setters and the rules are null-safe.
        QVERIFY(layer.removeMeshSublayer(mannings->id()));
        QVERIFY(layer.removeMeshSublayer(area->id()));
        QVERIFY(!layer.meshFillSublayer());
        QVERIFY(!layer.showContours());
        layer.setShowContours(true);
        layer.setContourIntervalCount(5);
        QCOMPARE(layer.contourIntervalCount(), 10);
        QVERIFY(ruleNamed(layer.ruleList(), QStringLiteral("Contour bands")));
        QVERIFY(layer.removeMeshSublayer(QStringLiteral("mesh.edges")));
        QVERIFY(layer.removeMeshSublayer(QStringLiteral("mesh.vertices")));
        QVERIFY(!layer.meshEdgeSublayer() && !layer.meshNodeSublayer());
        QCOMPARE(layer.sublayers().size(), 5);
        // A re-added kind takes its historic place.
        auto *edges = layer.addEdgeSublayer({});
        QVERIFY(edges);
        QVERIFY(layer.sublayers().indexOf(edges) <
                layer.sublayers().indexOf(layer.meshBcSublayer()));
        auto *cells = layer.addCellSublayer("elevation");
        QVERIFY(cells);
        QCOMPARE(layer.sublayers().indexOf(cells), 0);
        auto *verts = layer.addVertexSublayer({});
        QVERIFY(verts);
        QVERIFY(layer.sublayers().indexOf(verts) >
                layer.sublayers().indexOf(layer.meshBcSublayer()));
        QVERIFY(layer.sublayers().indexOf(verts) <
                layer.sublayers().indexOf(layer.coupledNodeSublayer()));
    }

    /** @brief A snapshot recreates the rows by id with their attribute, style, visibility,
     *  opacity and paint order, and drops rows it does not list. */
    void jsonRoundTrip_recreatesRowsAndOrder()
    {
        SWMM2DMeshLayer source(stripMesh(), QStringLiteral("source.2dm"));
        auto *mannings = source.addCellSublayer("mannings");
        auto *tag = source.addCellSublayer("tag");
        auto *conveyance = source.addEdgeSublayer("conveyance");
        auto *z = source.addVertexSublayer("z");
        QVERIFY(mannings && tag && conveyance && z);
        mannings->fillStyle()->setFill(false);
        mannings->fillStyle()->setIsolines(true);
        mannings->fillStyle()->isolineStyle()->setLineWidthPx(2.5);
        mannings->setOpacity(0.4);
        tag->setVisible(false);
        tag->fillStyle()->setCategoryColor(1, QColor(10, 20, 30));
        conveyance->edgeStyle()->setWidthByAttributeKey("Length");
        z->nodeStyle()->setSizeByAttributeKey("couplingCd");
        // The user dragged the tag row below the Manning's row.
        QVERIFY(source.moveSublayer(source.sublayers().indexOf(tag),
                                    source.sublayers().indexOf(mannings)));
        QVERIFY(source.removeMeshSublayer(QStringLiteral("mesh.vertices")));
        const QJsonObject snapshot = ISublayerHost::saveSublayersToJson(source);
        writeJson(QStringLiteral("rows_roundtrip.json"), snapshot);
        QVERIFY(snapshot.contains("meshRows"));

        SWMM2DMeshLayer target(stripMesh(), QStringLiteral("target.2dm"));
        auto *stale = target.addCellSublayer("Area"); // not in the snapshot: goes
        QVERIFY(stale);
        const QString staleId = stale->id(); // the load deletes the row
        QSignalSpy rowsChanged(&target, &SWMM2DMeshLayer::meshSublayersChanged);
        ISublayerHost::loadSublayersFromJson(target, snapshot);
        QVERIFY(rowsChanged.count() >= 5);
        QCOMPARE(ids(target), ids(source));

        auto *m2 =
            qobject_cast<MeshFillSublayer *>(ISublayerHost::findSublayer(target, mannings->id()));
        QVERIFY(m2);
        QCOMPARE(m2->fillStyle()->colorByAttributeKey(), QByteArray("mannings"));
        QVERIFY(!m2->fillStyle()->fill());
        QVERIFY(m2->fillStyle()->isolines());
        QCOMPARE(m2->fillStyle()->isolineStyle()->lineWidthPx(), 2.5);
        QCOMPARE(m2->opacity(), 0.4);
        auto *t2 = qobject_cast<MeshFillSublayer *>(ISublayerHost::findSublayer(target, tag->id()));
        QVERIFY(t2 && !t2->isVisible());
        QCOMPARE(t2->fillStyle()->colorByAttributeKey(), QByteArray("tag"));
        QCOMPARE(t2->fillStyle()->categoryColorOverride(1), QColor(10, 20, 30));
        auto *c2 =
            qobject_cast<MeshEdgeSublayer *>(ISublayerHost::findSublayer(target, conveyance->id()));
        QVERIFY(c2);
        QCOMPARE(c2->edgeStyle()->colorByAttributeKey(), QByteArray("conveyance"));
        QCOMPARE(c2->edgeStyle()->widthByAttributeKey(), QByteArray("Length"));
        auto *z2 = qobject_cast<MeshNodeSublayer *>(ISublayerHost::findSublayer(target, z->id()));
        QVERIFY(z2);
        QCOMPARE(z2->nodeStyle()->colorByAttributeKey(), QByteArray("z"));
        QCOMPARE(z2->nodeStyle()->sizeByAttributeKey(), QByteArray("couplingCd"));
        QVERIFY(!ISublayerHost::findSublayer(target, QStringLiteral("mesh.vertices")));
        QVERIFY(!ISublayerHost::findSublayer(target, staleId));

        // copyDisplayStateFrom() mirrors the rows the same way (duplicate a layer).
        SWMM2DMeshLayer copy(stripMesh(), QStringLiteral("copy.2dm"));
        copy.copyDisplayStateFrom(source);
        QCOMPARE(ids(copy), ids(source));
    }

    /** @brief A project saved before the rows (nine sublayers) loads with its band and isoline
     *  sublayers folded into the first cell row: their visibility becomes the row's displays,
     *  their styles its embedded styles, and the row shows when any of the three showed. */
    void legacyProjectMergesBandsAndIsolinesIntoFill()
    {
        QFile f(QDir(dataDir()).filePath(QStringLiteral("legacy_nine_rows.json")));
        QVERIFY2(f.open(QIODevice::ReadOnly), qPrintable(f.fileName() + ": " + f.errorString()));
        const QJsonObject legacy = QJsonDocument::fromJson(f.readAll()).object();
        QVERIFY(!legacy.contains("meshRows"));
        QCOMPARE(legacy.value("sublayers").toArray().size(), 9);

        SWMM2DMeshLayer layer(stripMesh(), QStringLiteral("legacy.2dm"));
        ISublayerHost::loadSublayersFromJson(layer, legacy);
        // No band / isoline sublayers appear; the eight rows stay.
        QVERIFY(!ISublayerHost::findSublayer(layer, QStringLiteral("mesh.contourBands")));
        QVERIFY(!ISublayerHost::findSublayer(layer, QStringLiteral("mesh.isolines")));
        QCOMPARE(layer.sublayers().size(), 8);

        auto *fill = layer.meshFillSublayer();
        QVERIFY(fill);
        auto *st = fill->fillStyle();
        QVERIFY(fill->isVisible()); // hidden fill, visible bands and lines: the row shows
        QVERIFY(!st->fill());
        QVERIFY(st->filledContours());
        QVERIFY(st->isolines());
        QCOMPARE(fill->opacity(), 0.8); // the row keeps the fill's opacity
        QVERIFY(!st->bandStyle()->smoothBands());
        QCOMPARE(st->bandStyle()->scheme().rampName(), QStringLiteral("Viridis"));
        QCOMPARE(st->bandStyle()->bandCount(), 7);
        QCOMPARE(st->isolineStyle()->color(), QColor(0xff, 0, 0, 0xc8));
        QCOMPARE(st->isolineStyle()->lineWidthPx(), 1.5);
        QVERIFY(st->isolineStyle()->labels());
        QCOMPARE(st->isolineStyle()->isoValueCount(), 12);
        QCOMPARE(st->bandStyle()->attribute(), QStringLiteral("elevation"));
        // The compat getters the project serializer reads follow.
        QVERIFY(layer.showContours());
        QVERIFY(layer.filledContours());
        QCOMPARE(layer.contourIntervalCount(), 12);
        QCOMPARE(layer.contourLineWidth(), 1.5);
        // The other rows loaded as before.
        QVERIFY(!layer.meshBcSublayer()->isVisible());
        QCOMPARE(layer.meshEdgeSublayer()->edgeStyle()->lineWidthPx(), 0.6);
        QCOMPARE(layer.edgeZoomMinCellPx(), 6.0);

        // Saved again, the snapshot carries the marker, the row and no legacy rows; loading it
        // into a fresh layer is idempotent (the fold does not run twice).
        const QJsonObject resaved = ISublayerHost::saveSublayersToJson(layer);
        writeJson(QStringLiteral("legacy_folded.json"), resaved);
        QVERIFY(resaved.contains("meshRows"));
        QStringList savedIds;
        for (const auto &row : resaved.value("sublayers").toArray())
            savedIds << row.toObject().value("id").toString();
        QVERIFY(!savedIds.contains("mesh.contourBands") && !savedIds.contains("mesh.isolines"));
        SWMM2DMeshLayer again(stripMesh(), QStringLiteral("again.2dm"));
        ISublayerHost::loadSublayersFromJson(again, resaved);
        QCOMPARE(ids(again), ids(layer));
        auto *st2 = again.meshFillSublayer()->fillStyle();
        QVERIFY(!st2->fill() && st2->filledContours() && st2->isolines());
        QCOMPARE(st2->isolineStyle()->isoValueCount(), 12);

        // A legacy snapshot whose fill alone showed keeps a plain fill.
        QJsonObject plain = legacy;
        QJsonArray rows = plain.value("sublayers").toArray();
        for (int i = 0; i < rows.size(); ++i) {
            QJsonObject row = rows[i].toObject();
            const QString id = row.value("id").toString();
            row.insert("visible",
                       id == QLatin1String("mesh.fill") || id == QLatin1String("mesh.edges"));
            rows[i] = row;
        }
        plain.insert("sublayers", rows);
        SWMM2DMeshLayer plainLayer(stripMesh(), QStringLiteral("plain.2dm"));
        ISublayerHost::loadSublayersFromJson(plainLayer, plain);
        auto *ps = plainLayer.meshFillSublayer()->fillStyle();
        QVERIFY(plainLayer.meshFillSublayer()->isVisible());
        QVERIFY(ps->fill() && !ps->filledContours() && !ps->isolines());
    }

    /** @brief Every row carries legend inputs for its attribute: the categories present with
     *  their cell counts, or the span and samples of a numeric attribute; edge and vertex rows
     *  read the Phase 1 providers. */
    void legendInputsRefreshedPerRow()
    {
        SWMM2DMeshLayer layer(stripMesh(), QStringLiteral("legend.2dm"));
        auto *tag = layer.addCellSublayer("tag");
        auto *mannings = layer.addCellSublayer("mannings");
        auto *length = layer.addEdgeSublayer("Length");
        auto *boundary = layer.addEdgeSublayer("Boundary");
        auto *z = layer.addVertexSublayer("z");
        QVERIFY(tag && mannings && length && boundary && z);

        const auto &tagIn = tag->legendInputs();
        QVERIFY(tagIn.hasData);
        QCOMPARE(tagIn.present.size(), 2); // LAWN, PAD
        QCOMPARE(tagIn.counts.value(tagIn.present[0]) + tagIn.counts.value(tagIn.present[1]), 4);
        QCOMPARE(tagIn.names.size(), 2);

        const auto &mIn = mannings->legendInputs();
        QVERIFY(mIn.hasData && mIn.hasRange);
        QVERIFY2(std::abs(mIn.lo - 0.01) < 1e-6,
                 qPrintable(QString::number(mIn.lo))); // stored as float
        QVERIFY2(std::abs(mIn.hi - 0.1) < 1e-6, qPrintable(QString::number(mIn.hi)));
        QVERIFY(!mIn.samples.isEmpty());

        const auto &lIn = length->legendInputs();
        QVERIFY(lIn.hasData && lIn.hasRange);
        QVERIFY(lIn.lo >= 1.0 - 1e-6 && lIn.hi <= std::sqrt(2.0) + 1e-6);

        const auto &bIn = boundary->legendInputs();
        QVERIFY(bIn.hasData);
        QCOMPARE(bIn.present.size(), 2); // interior and boundary edges
        QCOMPARE(bIn.names, (QStringList{"No", "Yes"}));

        const auto &zIn = z->legendInputs();
        QVERIFY(zIn.hasData && zIn.hasRange);
        QCOMPARE(zIn.lo, 5.0);
        QCOMPARE(zIn.hi, 7.0);

        // The legacy fill row (elevation) keeps its range inputs; a uniform edge row none.
        const auto &fillIn = layer.meshFillSublayer()->legendInputs();
        QVERIFY(fillIn.hasRange);
        QCOMPARE(fillIn.lo, 5.0);
        QVERIFY(!layer.meshEdgeSublayer()->legendInputs().hasRange);

        // Display names and legend rows follow each row.
        QVERIFY2(mannings->displayName().startsWith("Manning"),
                 qPrintable(mannings->displayName()));
        QVERIFY(!length->legendSymbolItems().isEmpty());
        QVERIFY(!boundary->legendSymbolItems().isEmpty());
        QVERIFY(!z->legendSymbolItems().isEmpty());
    }

    /** @brief The Layer Styling dock's rules edit the first row of each kind, and follow a
     *  reordering: the bands / lines rules write the first cell row's embedded styles. */
    void rulesBindToFirstRows()
    {
        SWMM2DMeshLayer layer(stripMesh(), QStringLiteral("rules.2dm"));
        Rule *bands = ruleNamed(layer.ruleList(), QStringLiteral("Contour bands"));
        Rule *lines = ruleNamed(layer.ruleList(), QStringLiteral("Contour lines"));
        Rule *edges = ruleNamed(layer.ruleList(), QStringLiteral("Mesh edges"));
        QVERIFY(bands && lines && edges);

        std::unique_ptr<QObject> bandAdapter(SymbolStyleAdapter::createFor(bands));
        auto *band = qobject_cast<ContourBandSymbolStyleAdapter *>(bandAdapter.get());
        QVERIFY(band);
        band->setLowColor(QColor(255, 255, 0));
        QCOMPARE(layer.meshFillSublayer()->fillStyle()->bandStyle()->lowColor(),
                 QColor(255, 255, 0));

        std::unique_ptr<QObject> edgeAdapter(SymbolStyleAdapter::createFor(edges));
        auto *edge = qobject_cast<MeshEdgeSymbolStyleAdapter *>(edgeAdapter.get());
        QVERIFY(edge);
        edge->setLineWidthPx(2.25);
        QCOMPARE(layer.meshEdgeSublayer()->edgeStyle()->lineWidthPx(), 2.25);

        // A second cell row moved to the bottom becomes the first row the rules edit.
        auto *mannings = layer.addCellSublayer("mannings");
        QVERIFY(mannings);
        QVERIFY(layer.moveSublayer(layer.sublayers().indexOf(mannings), 0));
        QCOMPARE(layer.meshFillSublayer(), mannings);
        band->setLowColor(QColor(0, 255, 255));
        QCOMPARE(mannings->fillStyle()->bandStyle()->lowColor(), QColor(0, 255, 255));
        auto *legacy = qobject_cast<MeshFillSublayer *>(
            ISublayerHost::findSublayer(layer, QStringLiteral("mesh.fill")));
        QVERIFY(legacy);
        QCOMPARE(legacy->fillStyle()->bandStyle()->lowColor(), QColor(255, 255, 0));

        // The style dialog lists every row as a subject and Cancel restores an added row's edit.
        QUndoStack undo;
        LayerStyleDialog dialog(&layer, {}, nullptr, &undo);
        mannings->fillStyle()->setNoDataColor(QColor(1, 2, 3));
        dialog.reject();
        QVERIFY(mannings->fillStyle()->noDataColor() != QColor(1, 2, 3));
    }

    /** @brief The style panel is a checklist in the Layers-panel order: the headings of
     *  sublayerGroups() then Layer; each group lists its rows top of the paint stack first, then
     *  the attributes without a row; a Layers-panel reorder shows here; there is no Add button. */
    void panel_treeMirrorsLayersPanelOrder_noAddButton()
    {
        SWMM2DMeshLayer layer(stripMesh(), QStringLiteral("tree.2dm"));
        auto *mannings = layer.addCellSublayer("mannings");
        auto *area = layer.addCellSublayer("Area");
        auto *length = layer.addEdgeSublayer("Length");
        QVERIFY(mannings && area && length);
        QVERIFY(layer.moveSublayer(layer.sublayers().indexOf(area), 0)); // Area to the bottom
        Swmm2DMeshStylePanel panel(&layer);
        // No Add button: attributes are checked in the list. (The page's editors have buttons
        // of their own.)
        QVERIFY(child<QPushButton>(panel, "meshRowRemove"));
        for (auto *button : panel.findChildren<QPushButton *>())
            QVERIFY2(!button->text().contains(QStringLiteral("Add")), qPrintable(button->text()));
        auto *model = rowModel(panel);
        QVERIFY(model);
        QStringList headings;
        for (int r = 0; r < model->rowCount(); ++r)
            headings << model->item(r)->text();
        QCOMPARE(headings, layer.sublayerGroups() + QStringList{QStringLiteral("Layer")});
        const auto expectRows = [&] {
            const auto subs = layer.sublayers();
            for (int g = 0; g < layer.sublayerGroups().size(); ++g) {
                QStringList expected;
                for (int i = int(subs.size()) - 1; i >= 0; --i)
                    if (layer.sublayerGroup(subs[i]) == g)
                        expected << subs[i]->id();
                QCOMPARE(listedRows(rowModel(panel), g), expected);
                // Offers follow the rows.
                auto *heading = rowModel(panel)->item(g);
                for (int r = expected.size(); r < heading->rowCount(); ++r)
                    QVERIFY(heading->child(r)->data(Qt::UserRole).toString().startsWith(
                        QLatin1String("offer:")));
            }
        };
        expectRows();
        QCOMPARE(listedRows(model, 2),
                 (QStringList{mannings->id(), QStringLiteral("mesh.fill"), area->id()}));
        // Layer: Display, then the fixed rows top of the stack first.
        auto *layerGroup = model->item(3);
        QCOMPARE(layerGroup->child(0)->data(Qt::UserRole).toString(),
                 QStringLiteral("mesh.display"));
        QCOMPARE(layerGroup->child(1)->data(Qt::UserRole).toString(),
                 QStringLiteral("mesh.groundwaterMarkers"));
        QCOMPARE(layerGroup->child(5)->data(Qt::UserRole).toString(), QStringLiteral("mesh.bc"));
        // A Layers-panel reorder (childrenChanged) shows here.
        QVERIFY(layer.moveSublayer(layer.sublayers().indexOf(area),
                                   layer.sublayers().indexOf(mannings)));
        expectRows();
        QCOMPARE(listedRows(rowModel(panel), 2).first(), layer.cellRows().last()->id());
    }

    /** @brief Checking an offer adds the row and opens it; unchecking a row hides it and keeps
     *  it; Remove deletes it and lists the attribute again; the fixed rows are not removable. */
    void panel_checkOfferAddsRow_uncheckHides_removeDeletes()
    {
        SWMM2DMeshLayer layer(stripMesh(), QStringLiteral("offers.2dm"));
        Swmm2DMeshStylePanel panel(&layer);
        auto *offer = itemWithId(rowModel(panel), QStringLiteral("offer:1:conveyance"));
        QVERIFY(offer);
        offer->setCheckState(Qt::Checked);
        QTRY_COMPARE(layer.edgeRows().size(), 2); // the add is queued
        auto *row = layer.edgeRows().last();
        QCOMPARE(row->edgeStyle()->colorByAttributeKey(), QByteArray("conveyance"));
        QVERIFY(row->isVisible());
        QCOMPARE(currentId(panel), row->id());
        QVERIFY(!itemWithId(rowModel(panel), QStringLiteral("offer:1:conveyance")));
        auto *item = itemWithId(rowModel(panel), row->id());
        QVERIFY(item);
        QCOMPARE(item->checkState(), Qt::Checked);
        QCOMPARE(item->text(), row->displayName());
        item->setCheckState(Qt::Unchecked);
        QVERIFY(!row->isVisible());
        QCOMPARE(layer.edgeRows().size(), 2);
        row->setVisible(true); // following: the item re-checks
        QCOMPARE(itemWithId(rowModel(panel), row->id())->checkState(), Qt::Checked);
        auto *show = child<QCheckBox>(panel, "meshRowVisible");
        QVERIFY(show && show->isChecked());
        show->setChecked(false);
        QVERIFY(!row->isVisible());
        QCOMPARE(itemWithId(rowModel(panel), row->id())->checkState(), Qt::Unchecked);

        // Remove the uniform row: the Uniform color offer returns; the fixed rows refuse.
        QVERIFY(!itemWithId(rowModel(panel), QStringLiteral("offer:1:")));
        auto *remove = child<QPushButton>(panel, "meshRowRemove");
        QVERIFY(remove);
        QVERIFY(panel.focusSublayer(QStringLiteral("mesh.edges")));
        QVERIFY(remove->isEnabled());
        remove->click();
        QCOMPARE(layer.edgeRows().size(), 1);
        QCOMPARE(layer.meshEdgeSublayer(), row);
        QVERIFY(itemWithId(rowModel(panel), QStringLiteral("offer:1:")));
        QVERIFY(!currentId(panel).isEmpty());
        QVERIFY(currentId(panel) != QStringLiteral("mesh.edges"));
        QVERIFY(panel.focusSublayer(QStringLiteral("mesh.bc")));
        QVERIFY(!remove->isEnabled());
        QVERIFY(panel.focusSublayer(QStringLiteral("mesh.layer")));
        QVERIFY(!remove->isEnabled());
        writeJson(QStringLiteral("panel_offers.json"),
                  {{"edgeRowsAfterAdd", 2},
                   {"edgeRowsAfterRemove", int(layer.edgeRows().size())},
                   {"current", currentId(panel)}});
    }

    /** @brief focusSublayer() selects rows and fixed rows, shows the layer subject as Display
     *  and routes the legacy band / isoline ids to the first cell row's tabs; the style dialog
     *  opens on the routed item. */
    void dialog_focusSublayerRoutesRowsAndLegacyContourIds()
    {
        SWMM2DMeshLayer layer(stripMesh(), QStringLiteral("routes.2dm"));
        auto *mannings = layer.addCellSublayer("mannings");
        QVERIFY(mannings);
        Swmm2DMeshStylePanel panel(&layer);
        QVERIFY(panel.focusSublayer(mannings->id()));
        QCOMPARE(currentId(panel), mannings->id());
        QCOMPARE(child<QLabel>(panel, "meshRowField")->text(), QStringLiteral("Manning's n"));
        QVERIFY(panel.focusSublayer(QStringLiteral("mesh.contourBands")));
        QCOMPARE(currentId(panel), QStringLiteral("mesh.fill"));
        QCOMPARE(currentTab(panel), QStringLiteral("meshFilledContoursTab"));
        QVERIFY(panel.focusSublayer(QStringLiteral("mesh.isolines")));
        QCOMPARE(currentTab(panel), QStringLiteral("meshContourLinesTab"));
        QVERIFY(panel.focusSublayer(QStringLiteral("mesh.layer")));
        QCOMPARE(currentId(panel), QStringLiteral("mesh.display"));
        QVERIFY(child<QWidget>(panel, "meshDisplayPage"));
        QVERIFY(panel.focusSublayer(QStringLiteral("mesh.bc")));
        QVERIFY(!panel.focusSublayer(QStringLiteral("nope")));
        QCOMPARE(currentId(panel), QStringLiteral("mesh.bc"));
        // The last shown tab stays in front across rows.
        QVERIFY(panel.focusSublayer(mannings->id()));
        QCOMPARE(currentTab(panel), QStringLiteral("meshContourLinesTab"));

        LayerStyleDialog dialog(&layer, mannings->id());
        auto *opened = dialog.findChild<Swmm2DMeshStylePanel *>();
        QVERIFY(opened);
        QCOMPARE(currentId(*opened), mannings->id());
        LayerStyleDialog legacy(&layer, QStringLiteral("mesh.isolines"));
        auto *openedLegacy = legacy.findChild<Swmm2DMeshStylePanel *>();
        QVERIFY(openedLegacy);
        QCOMPARE(currentId(*openedLegacy), QStringLiteral("mesh.fill"));
        QCOMPARE(currentTab(*openedLegacy), QStringLiteral("meshContourLinesTab"));

        QVERIFY(panel.focusSublayer(QStringLiteral("mesh.fill")));
        panel.resize(860, 920);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        QVERIFY(panel.grab().save(QDir(outputDir()).filePath(QStringLiteral("panel_cells.png"))));
    }

    /** @brief A keyed edge row's page has a Symbology tab with the attribute's classes and a
     *  Width by combo of numeric attributes writing the style; the uniform row keeps its color
     *  and its Slope emphasis tab. */
    void panel_edgeRowWidthByWritesStyle()
    {
        SWMM2DMeshLayer layer(stripMesh(), QStringLiteral("edgewidth.2dm"));
        auto *length = layer.addEdgeSublayer("Length");
        QVERIFY(length);
        Swmm2DMeshStylePanel panel(&layer);
        QVERIFY(panel.focusSublayer(length->id()));
        auto *tabs = child<QTabWidget>(panel, "meshRowDisplayTabs");
        QVERIFY(tabs);
        QCOMPARE(tabs->count(), 1); // no slope tab for a keyed row
        QCOMPARE(tabs->widget(0)->objectName(), QStringLiteral("meshEdgeSymbologyTab"));
        QVERIFY(child<ClassificationEditor>(panel, "meshEdgeClassEditor"));
        QVERIFY(!child<ColorButton>(panel, "meshEdgeColor"));
        auto *widthBy = child<QComboBox>(panel, "meshEdgeWidthBy");
        auto *lo = child<QDoubleSpinBox>(panel, "meshEdgeWidthMin");
        auto *hi = child<QDoubleSpinBox>(panel, "meshEdgeWidthMax");
        QVERIFY(widthBy && lo && hi);
        QCOMPARE(widthBy->currentData().toString(), QString());
        QVERIFY(!lo->isEnabled() && !hi->isEnabled());
        QCOMPARE(widthBy->findData(QStringLiteral("bcType")), -1); // categories are no widths
        widthBy->setCurrentIndex(widthBy->findData(QStringLiteral("Length")));
        QCOMPARE(length->edgeStyle()->widthByAttributeKey(), QByteArray("Length"));
        QVERIFY(lo->isEnabled() && hi->isEnabled());
        lo->setValue(1.0);
        hi->setValue(6.0);
        QCOMPARE(length->edgeStyle()->widthMinPx(), 1.0);
        QCOMPARE(length->edgeStyle()->widthMaxPx(), 6.0);
        // Following: an edit elsewhere shows here.
        length->edgeStyle()->setWidthByAttributeKey({});
        QCOMPARE(widthBy->currentData().toString(), QString());
        QVERIFY(!lo->isEnabled());

        QVERIFY(panel.focusSublayer(QStringLiteral("mesh.edges")));
        tabs = child<QTabWidget>(panel, "meshRowDisplayTabs");
        QVERIFY(tabs);
        QCOMPARE(tabs->count(), 2);
        QCOMPARE(tabs->widget(1)->objectName(), QStringLiteral("meshEdgeSlopeTab"));
        auto *color = child<ColorButton>(panel, "meshEdgeColor");
        QVERIFY(color);
        color->setColor(QColor(9, 8, 7));
        QCOMPARE(layer.meshEdgeSublayer()->edgeStyle()->color(), QColor(9, 8, 7));
        auto *useSlope = child<QCheckBox>(panel, "meshEdgeUseSlope");
        QVERIFY(useSlope && useSlope->isChecked());
        useSlope->setChecked(false);
        QVERIFY(!layer.meshEdgeSublayer()->edgeStyle()->useSlopeDrivenWidth());
        QVERIFY(panel.focusSublayer(length->id()));
        panel.resize(860, 920);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        QVERIFY(panel.grab().save(QDir(outputDir()).filePath(QStringLiteral("panel_edges.png"))));
    }

    /** @brief A keyed vertex row's page shows the category editor, and its Size by combo, size
     *  bounds and shape write and follow the style; the uniform row has a color. */
    void panel_vertexRowSizeByWritesStyle()
    {
        SWMM2DMeshLayer layer(stripMesh(), QStringLiteral("vertexsize.2dm"));
        auto *tag = layer.addVertexSublayer("tag");
        QVERIFY(tag);
        Swmm2DMeshStylePanel panel(&layer);
        QVERIFY(panel.focusSublayer(tag->id()));
        QVERIFY(child<MeshCategoryClassEditor>(panel, "meshVertexCategoryEditor"));
        QVERIFY(!child<ColorButton>(panel, "meshVertexColor"));
        auto *sizeBy = child<QComboBox>(panel, "meshVertexSizeBy");
        auto *lo = child<QDoubleSpinBox>(panel, "meshVertexSizeMin");
        auto *hi = child<QDoubleSpinBox>(panel, "meshVertexSizeMax");
        auto *shape = child<QComboBox>(panel, "meshVertexShape");
        QVERIFY(sizeBy && lo && hi && shape);
        QVERIFY(!lo->isEnabled());
        QCOMPARE(sizeBy->findData(QStringLiteral("tag")), -1);
        sizeBy->setCurrentIndex(sizeBy->findData(QStringLiteral("z")));
        QCOMPARE(tag->nodeStyle()->sizeByAttributeKey(), QByteArray("z"));
        QVERIFY(lo->isEnabled() && hi->isEnabled());
        lo->setValue(2.0);
        hi->setValue(12.0);
        QCOMPARE(tag->nodeStyle()->sizeMinPx(), 2.0);
        QCOMPARE(tag->nodeStyle()->sizeMaxPx(), 12.0);
        shape->setCurrentIndex(shape->findData(int(MeshNodeStyle::Square)));
        QCOMPARE(tag->nodeStyle()->shape(), MeshNodeStyle::Square);
        tag->nodeStyle()->setShape(MeshNodeStyle::Diamond);
        QCOMPARE(shape->currentData().toInt(), int(MeshNodeStyle::Diamond));
        QVERIFY(panel.focusSublayer(QStringLiteral("mesh.vertices")));
        QVERIFY(child<ColorButton>(panel, "meshVertexColor"));
        QVERIFY(!child<MeshCategoryClassEditor>(panel, "meshVertexCategoryEditor"));
    }
};

QTEST_MAIN(TestMeshRows)
#include "test_meshrows.moc"
