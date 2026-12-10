/**
 * @file      test_nodecoupling2d_edits.cpp
 * @brief     1D↔2D node coupling edits (fine-scale coupling plan §7.1–7.2):
 *         the coupling selector's staged bulk edits and their Apply as one
 *         undoable step through SWMMModelLayer, read back from the engine.
 *
 * Fixture: tests/gui/data/mini_2d.inp (junction J1, an outfall, a 2D mesh).
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "layers/nodestructureedits.h"
#include "layers/swmmmodellayer.h"
#include "map/mapcanvas.h"
#include "map/mapundostack.h"
#include "map/tools/maptoolidentify.h"
#include "project/openswmmvisworkspace.h"
#include "swmmvisprojectwindow.h"
#include "ui/widgets/nodecouplingselector.h"
#include "ui/panels/swmmattributetablemodel.h"
#include "ui/panels/attributetablepanel.h"
#include "ui/panels/propertiespanel.h"
#include "ui/properties/attributegroups.h"
#include "ui/properties/swmmnodepropertyadapter.h"
#include <openswmm/engine/openswmm_model.h>

#include <QComboBox>
#include <QTableView>
#include <QTreeView>
#include <QUndoStack>
#include <QClipboard>
#include <QApplication>
#include <QBrush>
#include <QGuiApplication>
#include <QPalette>

#include <QDir>
#include <QFile>
#include <QObject>
#include <QSignalSpy>
#include <QTest>

namespace
{

int columnFor(SWMMAttributeTableModel &table, const QString &tag)
{
    const auto specs = table.columnSpecs();
    for (int c = 0; c < specs.size(); ++c)
        if (specs[c].setter == tag) return c;
    return -1;
}

QModelIndex propertyValue(QAbstractItemModel *model, const QString &label,
                         const QModelIndex &parent = {})
{
    for (int row = 0; row < model->rowCount(parent); ++row) {
        const auto index = model->index(row, 0, parent);
        if (index.data().toString().startsWith(label)) return index.siblingAtColumn(1);
        const auto child = propertyValue(model, label, index);
        if (child.isValid()) return child;
    }
    return {};
}

/** @brief Set the project's [2D_OPTIONS] COUPLING_LAW the way the Simulation Options dialog
 *         does (the 2D setter, then optionsChanged), since setOption() writes [OPTIONS] only.
 * @param[in] layer Open model layer.
 * @param[in] law ORIFICE or WEIR_ORIFICE.
 * @return True when the engine accepted the law. */
bool setProjectLaw(SWMMModelLayer *layer, const char *law)
{
    if (swmm_options_set_ext(layer->engine(), "COUPLING_LAW", law) != 0)
        return false;
    emit layer->optionsChanged({QStringLiteral("COUPLING_LAW")});
    return true;
}

/** @brief Locate the node-coupling fixture.
 * @return mini_2d.inp under SWMMVIS_GUI_TEST_DATA or ".". */
QString fixturePath()
{
    return QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")))
        .filePath(QStringLiteral("mini_2d.inp"));
}

struct Harness {
    OpenSWMMVisWorkspace *ws = nullptr;
    SWMMVisProjectWindow *window = nullptr;
    MapCanvas *canvas = nullptr;
    SWMMModelLayer *layer = nullptr;

    /** @brief Allocate/load the owned coupling project and borrow its canvas/layer.
     * @return True when load succeeds and canvas/layer/undo stack exist, otherwise false; destructor cleans allocated owners. */
    bool open(const QString &path = fixturePath())
    {
        ws = OpenSWMMVisWorkspace::newInstance(QString(), nullptr);
        window = new SWMMVisProjectWindow(ws, path, nullptr);
        QList<QString> warnings, errors;
        if (!window->loadModel(warnings, errors))
            return false;
        canvas = window->canvas();
        layer = window->modelLayer();
        return canvas && layer && canvas->undoStack();
    }
    /** @brief Destroy the owned project before its workspace; canvas and model pointers are borrowed children. */
    ~Harness()
    {
        delete window;
        delete ws;
    }
    /** @brief Read a node coupling state for assertions.
     * @param[in] node Node name expected to resolve in the opened layer.
     * @return State populated by the unchecked layer getter, or default/partially populated state on failure. */
    nodecoupling2d::State state(const QString &node) const
    {
        nodecoupling2d::State s;
        layer->nodeCoupling2D(node, &s);
        return s;
    }
};

} // namespace

class TestNodeCoupling2DEdits : public QObject
{
    Q_OBJECT
private slots:
    void propertyPanelRefreshesFreeRelaxationOnTypeSwitch()
    {
        Harness h;
        QVERIFY(h.open());
        PropertiesPanel panel;
        panel.setProject(h.layer);
        IdentifyResult identified;
        identified.layerName = h.layer->name();
        identified.features = {h.layer->identifyByName("O1", SWMMModelLayer::kKindNode)};
        panel.showIdentifyResults({identified});
        auto *tree = panel.findChild<QTreeView *>();
        auto *adapter = panel.findChild<SWMMOutfallPropertyAdapter *>();
        QVERIFY(tree && tree->model() && adapter);
        auto relaxation = [&] { return propertyValue(tree->model(), "2D Tailwater Relaxation"); };
        auto hidden = [&](const QModelIndex &value) {
            return tree->isRowHidden(value.row(), value.parent());
        };
        QVERIFY(relaxation().isValid());
        // FREE: the unauthored row does not apply, so it is hidden as well as locked.
        QVERIFY(!(relaxation().flags() & Qt::ItemIsEditable));
        QVERIFY(hidden(relaxation()));
        const auto label = adapter->displayLabelFor("couplingTailwaterRelax");
        adapter->setOutfallType(SWMMNodePropertyAdapter::NORMAL);
        QCOMPARE(adapter->displayLabelFor("couplingTailwaterRelax"), label);
        QVERIFY(relaxation().flags() & Qt::ItemIsEditable);
        QVERIFY(!hidden(relaxation()));
        adapter->setOutfallType(SWMMNodePropertyAdapter::FREE);
        QVERIFY(!(relaxation().flags() & Qt::ItemIsEditable));
        QVERIFY(hidden(relaxation()));
        const auto spread = propertyValue(tree->model(), "2D Discharge Spread");
        QVERIFY(spread.flags() & Qt::ItemIsEditable);
        QVERIFY(!hidden(spread));
        // An authored token keeps its row on screen, read-only, when it stops applying.
        adapter->setOutfallType(SWMMNodePropertyAdapter::NORMAL);
        adapter->setCouplingTailwaterRelax("10");
        adapter->setOutfallType(SWMMNodePropertyAdapter::FREE);
        QCOMPARE(h.state("O1").params.value("TAILWATER_RELAX"), QString("10"));
        QVERIFY(!(relaxation().flags() & Qt::ItemIsEditable));
        QVERIFY(!hidden(relaxation()));
    }

    // The 2D Coupling group is contextual: a structure's own parameters are shown and
    // editable, the others hidden, and an authored token of a key the structure does not
    // use stays visible read-only until the structure changes.
    void propertyPanelHidesInapplicableCouplingRows()
    {
        Harness h;
        QVERIFY(h.open());
        // The structure rules alone: WEIR_ORIFICE reads every structure key (the fixture
        // inherits the engine's ORIFICE default, under which they would all be hidden).
        QVERIFY(setProjectLaw(h.layer, "WEIR_ORIFICE"));
        PropertiesPanel panel;
        panel.setProject(h.layer);
        IdentifyResult identified;
        identified.layerName = h.layer->name();
        identified.features = {h.layer->identifyByName("J1", SWMMModelLayer::kKindNode)};
        panel.showIdentifyResults({identified});
        auto *tree = panel.findChild<QTreeView *>();
        auto *adapter = panel.findChild<SWMMJunctionPropertyAdapter *>();
        QVERIFY(tree && tree->model() && adapter);
        auto row = [&](const QString &key) {
            return propertyValue(tree->model(), nodecoupling2d::keyLabel(key));
        };
        auto hidden = [&](const QString &key) {
            const auto v = row(key);
            return v.isValid() && tree->isRowHidden(v.row(), v.parent());
        };
        auto editable = [&](const QString &key) {
            return bool(row(key).flags() & Qt::ItemIsEditable);
        };
        // One group holds the setup rows and every parameter row.
        QModelIndex group;
        for (int r = 0; r < tree->model()->rowCount() && !group.isValid(); ++r)
            if (tree->model()->index(r, 0).data().toString() == "2D Coupling")
                group = tree->model()->index(r, 0);
        QVERIFY(group.isValid());
        QVERIFY(propertyValue(tree->model(), "2D Coupleable", group).isValid());
        QVERIFY(propertyValue(tree->model(), nodecoupling2d::typeColumnLabel(), group).isValid());
        QCOMPARE(row("D").parent(), group);
        for (const auto &sub : {"Setup", "Geometry", "Exchange", "Outfall"})
            QVERIFY2(!propertyValue(tree->model(), sub).isValid(), sub);
        // MANHOLE (the junction default): diameter, chamber and exchange rows only.
        for (const auto &key : nodecoupling2d::paramKeys()) {
            if (key == "SPREAD" || key == "TAILWATER_RELAX")
                continue;
            QVERIFY2(row(key).isValid(), qPrintable(key));
            const bool applies = nodecoupling2d::keyApplies(nodecoupling2d::Manhole, key);
            QCOMPARE(hidden(key), !applies);
            QCOMPARE(editable(key), applies);
        }
        QVERIFY(!hidden("D") && hidden("PERIMETER") && hidden("AREA") && !hidden("H_EPS"));
        // A GRATE authored with a stale diameter: perimeter/area appear, the stale
        // diameter stays visible but read-only.
        auto stale = h.state("J1");
        stale.authored = true;
        stale.type = nodecoupling2d::Grate;
        stale.params = {{"D", "0.9"}, {"AREA", "0.2"}};
        QString error;
        QVERIFY2(h.layer->pushNodeCoupling2DEdits({stale}, "t", &error), qPrintable(error));
        QVERIFY(!hidden("PERIMETER") && editable("PERIMETER"));
        QVERIFY(!hidden("AREA") && editable("AREA"));
        QVERIFY(!hidden("D") && !editable("D"));
        QCOMPARE(row("D").data(Qt::EditRole).toString(), QString("0.9"));
        // Switching the structure clears its parameters: the diameter row is editable
        // again and the inlet rows go.
        adapter->setCouplingType(SWMMNodePropertyAdapter::MANHOLE);
        QVERIFY(h.state("J1").params.isEmpty());
        QVERIFY(!hidden("D") && editable("D"));
        QVERIFY(hidden("PERIMETER") && hidden("AREA"));
        // Not coupleable: every parameter row hidden, the setup rows stay.
        adapter->setCoupleable(false);
        for (const auto &key : nodecoupling2d::paramKeys())
            if (key != "SPREAD" && key != "TAILWATER_RELAX")
                QVERIFY2(hidden(key), qPrintable(key));
        const auto coupleable = propertyValue(tree->model(), "2D Coupleable", group);
        QVERIFY(!tree->isRowHidden(coupleable.row(), coupleable.parent()));
        adapter->setCoupleable(true);
        QVERIFY(!hidden("D") && editable("D"));
    }

    // The attribute table applies the same rule: inapplicable cells read "—" and are locked,
    // an authored stale token is shown locked, and a value for an inapplicable key is
    // refused with a message naming the key and the structure.
    void attributeTableBlanksAndLocksInapplicableKeys()
    {
        Harness h;
        QVERIFY(h.open());
        // The structure rules alone: WEIR_ORIFICE reads every structure key (the fixture
        // inherits the engine's ORIFICE default, under which they would all be hidden).
        QVERIFY(setProjectLaw(h.layer, "WEIR_ORIFICE"));
        SWMMAttributeTableModel table;
        table.setSource(h.layer, SWMMModelLayer::CatJunctions);
        table.setUndoStack(h.canvas->undoStack());
        auto cell = [&](const QString &key) {
            return table.index(0, columnFor(table, "node_2d_param_" + key));
        };
        const QString dash = QString::fromUtf8("\u2014");
        QCOMPARE(table.data(cell("PERIMETER")).toString(), dash);
        QCOMPARE(table.data(cell("AREA")).toString(), dash);
        QVERIFY(table.data(cell("PERIMETER"), Qt::EditRole).toString().isEmpty());
        QVERIFY(!(table.flags(cell("PERIMETER")) & Qt::ItemIsEditable));
        QVERIFY(!table.data(cell("D")).isValid());
        QVERIFY(table.flags(cell("D")) & Qt::ItemIsEditable);
        QVERIFY(table.flags(cell("H_EPS")) & Qt::ItemIsEditable);
        QVERIFY(!table.setData(cell("PERIMETER"), "1.5"));
        QString error;
        const int depth = h.canvas->undoStack()->count();
        QVERIFY(!table.applyScalarEdits({"J1"}, {{"2D PERIMETER", "1.5"}}, h.canvas->undoStack(),
                                        &error));
        QVERIFY2(error.contains(nodecoupling2d::keyLabel("PERIMETER")) &&
                     error.contains("MANHOLE") && error.contains("J1"),
                 qPrintable(error));
        QCOMPARE(h.canvas->undoStack()->count(), depth);
        QVERIFY(!h.state("J1").authored);
        // The table locks the cell outright; the shared record path still lets a blank
        // through, so a stale token can always be cleared without choosing its structure.
        QVERIFY(
            !table.applyScalarEdits({"J1"}, {{"2D PERIMETER", ""}}, h.canvas->undoStack(), &error));
        QVERIFY(nodestructure::applyFields(h.layer, {"J1"}, {{"node_2d_param_PERIMETER", ""}},
                                           h.canvas->undoStack(), &error));
        QVERIFY(!nodestructure::applyFields(h.layer, {"J1"}, {{"node_2d_param_PERIMETER", "1.5"}},
                                            h.canvas->undoStack(), &error));
        QVERIFY2(error.contains("PERIMETER") && error.contains("MANHOLE"), qPrintable(error));
        QCOMPARE(h.canvas->undoStack()->count(), depth);
        // A stale authored diameter on a grate is visible and locked.
        auto stale = h.state("J1");
        stale.authored = true;
        stale.type = nodecoupling2d::Grate;
        stale.params = {{"D", "0.9"}};
        QVERIFY2(h.layer->pushNodeCoupling2DEdits({stale}, "t", &error), qPrintable(error));
        QCOMPARE(table.data(cell("D")).toDouble(), 0.9);
        QCOMPARE(table.data(cell("D"), Qt::EditRole).toString(), QString("0.9"));
        QVERIFY(!(table.flags(cell("D")) & Qt::ItemIsEditable));
        QVERIFY(!table.setData(cell("D"), "1.0"));
        QVERIFY(table.flags(cell("AREA")) & Qt::ItemIsEditable);
        QVERIFY(!table.data(cell("AREA")).isValid());
        // Choosing another structure clears the stale token: on a CURB the diameter
        // cell reads "—".
        QVERIFY(table.setData(table.index(0, columnFor(table, "node_2d_coupling_type")), 3));
        QVERIFY(h.state("J1").params.isEmpty());
        QCOMPARE(table.data(cell("D")).toString(), dash);
        // Outfalls: a FREE boundary locks and dashes the relaxation cell.
        table.setSource(h.layer, SWMMModelLayer::CatOutfalls);
        QCOMPARE(table.data(cell("TAILWATER_RELAX")).toString(), dash);
        QVERIFY(!table.data(cell("SPREAD")).isValid());
        QVERIFY(!table.applyScalarEdits({"O1"}, {{"2D TAILWATER_RELAX", "5"}},
                                        h.canvas->undoStack(), &error));
        QVERIFY2(error.contains(nodecoupling2d::keyLabel("TAILWATER_RELAX")) &&
                     error.contains("OUTFALL"),
                 qPrintable(error));
    }

    // The exchange law narrows the structure rule: the engine reads the geometry, lid,
    // crest, coefficient and regularization keys only under WEIR_ORIFICE. A node's own LAW
    // wins over the project's COUPLING_LAW, and a missing law reads as the ORIFICE default.
    void keyAppliesFollowsTheExchangeLaw()
    {
        const QStringList weirOrificeOnly = {"D",     "PERIMETER", "AREA", "LID_OPEN_FRACTION",
                                             "CREST", "COEFFS",    "CW",   "CSW",
                                             "COI",   "COO",       "H_EPS"};
        for (const auto &key : nodecoupling2d::paramKeys()) {
            for (const int type :
                 {nodecoupling2d::Manhole, nodecoupling2d::Grate, nodecoupling2d::Curb,
                  nodecoupling2d::Open, nodecoupling2d::Outfall}) {
                const bool weir = nodecoupling2d::keyApplies(type, key, false, true);
                const bool orifice = nodecoupling2d::keyApplies(type, key, false, false);
                QCOMPARE(nodecoupling2d::keyApplies(type, key), weir);
                QCOMPARE(orifice, weir && !weirOrificeOnly.contains(key));
            }
        }
        for (const char *key : {"LAW", "CHAMBER_AREA", "BLOWOUT_DURATION"})
            QVERIFY2(nodecoupling2d::keyApplies(nodecoupling2d::Manhole, key, false, false), key);
        QVERIFY(nodecoupling2d::keyApplies(nodecoupling2d::Outfall, "SPREAD", false, false));

        QVERIFY(!nodecoupling2d::weirOrificeLaw(nullptr, QString()));
        QVERIFY(nodecoupling2d::weirOrificeLaw(nullptr, "weir_orifice"));
        Harness h;
        QVERIFY(h.open());
        QVERIFY(!nodecoupling2d::weirOrificeLaw(h.layer->engine(), QString()));
        QVERIFY(setProjectLaw(h.layer, "WEIR_ORIFICE"));
        QVERIFY(nodecoupling2d::weirOrificeLaw(h.layer->engine(), QString()));
        QVERIFY(!nodecoupling2d::weirOrificeLaw(h.layer->engine(), "ORIFICE"));
    }

    // In the Properties panel a MANHOLE under the default ORIFICE law shows only the law,
    // chamber and blowout rows; choosing WEIR_ORIFICE on the node or for the project brings
    // the diameter, crest and coefficient rows back; an authored coefficient stays visible
    // read-only when the law stops reading it.
    void propertyPanelCouplingRowsFollowTheExchangeLaw()
    {
        Harness h;
        QVERIFY(h.open());
        PropertiesPanel panel;
        panel.setProject(h.layer);
        IdentifyResult identified;
        identified.layerName = h.layer->name();
        identified.features = {h.layer->identifyByName("J1", SWMMModelLayer::kKindNode)};
        panel.showIdentifyResults({identified});
        auto *tree = panel.findChild<QTreeView *>();
        auto *adapter = panel.findChild<SWMMJunctionPropertyAdapter *>();
        QVERIFY(tree && tree->model() && adapter);
        auto row = [&](const QString &key) {
            return propertyValue(tree->model(), nodecoupling2d::keyLabel(key));
        };
        auto shown = [&](const QString &key) {
            const auto v = row(key);
            return v.isValid() && !tree->isRowHidden(v.row(), v.parent());
        };
        auto editable = [&](const QString &key) {
            return bool(row(key).flags() & Qt::ItemIsEditable);
        };
        const QStringList always = {"LAW", "CHAMBER_AREA", "BLOWOUT_DURATION"};
        const QStringList weirOnly = {
            "D", "LID_OPEN_FRACTION", "CREST", "COEFFS", "CW", "CSW", "COI", "COO", "H_EPS"};
        auto expectLaw = [&](bool weir) {
            for (const auto &key : always)
                if (!shown(key) || !editable(key))
                    return QStringLiteral("%1 should be editable").arg(key);
            for (const auto &key : weirOnly)
                if (shown(key) != weir || editable(key) != weir)
                    return QStringLiteral("%1 should be %2").arg(key, weir ? "shown" : "hidden");
            if (shown("PERIMETER") || shown("AREA"))
                return QStringLiteral("a MANHOLE has no perimeter or area");
            return QString();
        };
        QCOMPARE(expectLaw(false), QString());
        adapter->setCouplingLaw(SWMMNodePropertyAdapter::WEIR_ORIFICE);
        QCOMPARE(h.state("J1").params.value("LAW"), QString("WEIR_ORIFICE"));
        QCOMPARE(expectLaw(true), QString());
        adapter->setCouplingCw("0.5");
        QCOMPARE(h.state("J1").params.value("CW"), QString("0.5"));
        adapter->setCouplingLaw(SWMMNodePropertyAdapter::ORIFICE);
        QVERIFY(shown("CW") && !editable("CW"));
        QCOMPARE(row("CW").data(Qt::EditRole).toString(), QString("0.5"));
        QVERIFY(!shown("D") && !shown("CREST"));
        adapter->setCouplingCw(QString());
        QVERIFY(!shown("CW"));
        // Inheriting the law: the rows follow the project's COUPLING_LAW as it changes.
        adapter->setCouplingLaw(SWMMNodePropertyAdapter::LAW_GLOBAL);
        QVERIFY(!h.state("J1").params.contains("LAW"));
        QCOMPARE(expectLaw(false), QString());
        QVERIFY(setProjectLaw(h.layer, "WEIR_ORIFICE"));
        QCOMPARE(expectLaw(true), QString());
        QVERIFY(setProjectLaw(h.layer, "ORIFICE"));
        QCOMPARE(expectLaw(false), QString());
    }

    // The attribute table and the shared write path apply the same law rule: under ORIFICE a
    // diameter cell reads "—" and is locked, a value is refused with a message that names the
    // law, a LAW and a diameter in one edit land together (the law first), and a project law
    // change repaints the table.
    void attributeTableAndPasteFollowTheExchangeLaw()
    {
        Harness h;
        QVERIFY(h.open());
        SWMMAttributeTableModel table;
        table.setSource(h.layer, SWMMModelLayer::CatJunctions);
        table.setUndoStack(h.canvas->undoStack());
        auto cell = [&](const QString &key) {
            return table.index(0, columnFor(table, "node_2d_param_" + key));
        };
        const QString dash = QString::fromUtf8("—");
        QCOMPARE(table.data(cell("D")).toString(), dash);
        QVERIFY(!(table.flags(cell("D")) & Qt::ItemIsEditable));
        QVERIFY(table.flags(cell("CHAMBER_AREA")) & Qt::ItemIsEditable);
        QVERIFY(table.flags(cell("LAW")) & Qt::ItemIsEditable);
        // Locked cells are drawn in the disabled text color; editable ones keep the default.
        const auto disabled = QGuiApplication::palette().brush(QPalette::Disabled, QPalette::Text);
        QCOMPARE(table.data(cell("D"), Qt::ForegroundRole).value<QBrush>(), disabled);
        QCOMPARE(table.data(cell("CW"), Qt::ForegroundRole).value<QBrush>(), disabled);
        QVERIFY(!table.data(cell("CHAMBER_AREA"), Qt::ForegroundRole).isValid());
        QVERIFY(!table.data(cell("LAW"), Qt::ForegroundRole).isValid());
        QVERIFY(!table.setData(cell("D"), "0.9"));
        QString error;
        const int depth = h.canvas->undoStack()->count();
        QVERIFY(!table.applyScalarEdits({"J1"}, {{"2D D", "0.9"}}, h.canvas->undoStack(), &error));
        QVERIFY2(error.contains(nodecoupling2d::keyLabel("D")) && error.contains("WEIR_ORIFICE") &&
                     error.contains("J1"),
                 qPrintable(error));
        QVERIFY(!nodestructure::applyFields(h.layer, {"J1"}, {{"node_2d_param_CW", "0.5"}},
                                            h.canvas->undoStack(), &error));
        QVERIFY2(error.contains("CW") && error.contains("WEIR_ORIFICE") && error.contains("J1"),
                 qPrintable(error));
        QCOMPARE(h.canvas->undoStack()->count(), depth);
        QVERIFY2(nodestructure::applyFields(
                     h.layer, {"J1"},
                     {{"node_2d_param_LAW", "WEIR_ORIFICE"}, {"node_2d_param_D", "0.9"}},
                     h.canvas->undoStack(), &error),
                 qPrintable(error));
        QCOMPARE(h.canvas->undoStack()->count(), depth + 1);
        QCOMPARE(h.state("J1").params.value("D"), QString("0.9"));
        QVERIFY(table.flags(cell("D")) & Qt::ItemIsEditable);
        h.canvas->undoStack()->undo();
        QVERIFY(!h.state("J1").authored);
        QSignalSpy repaint(&table, &QAbstractItemModel::dataChanged);
        QVERIFY(setProjectLaw(h.layer, "WEIR_ORIFICE"));
        QVERIFY(!repaint.isEmpty());
        QVERIFY(!table.data(cell("D")).isValid());
        QVERIFY(table.flags(cell("D")) & Qt::ItemIsEditable);
        QVERIFY(!table.data(cell("D"), Qt::ForegroundRole).isValid());
        // A value kept for a key the law no longer reads is shown, locked and greyed.
        QVERIFY(nodestructure::applyFields(h.layer, {"J1"}, {{"node_2d_param_D", "0.9"}},
                                           h.canvas->undoStack(), &error));
        QVERIFY(setProjectLaw(h.layer, "ORIFICE"));
        QCOMPARE(table.data(cell("D")).toDouble(), 0.9);
        QVERIFY(!(table.flags(cell("D")) & Qt::ItemIsEditable));
        QCOMPARE(table.data(cell("D"), Qt::ForegroundRole).value<QBrush>(), disabled);
    }

    void attributeParametersValidateAndUndo()
    {
        Harness h;
        QVERIFY(h.open());
        // The structure rules alone: WEIR_ORIFICE reads every structure key (the fixture
        // inherits the engine's ORIFICE default, under which they would all be hidden).
        QVERIFY(setProjectLaw(h.layer, "WEIR_ORIFICE"));
        SWMMAttributeTableModel table;
        table.setSource(h.layer, SWMMModelLayer::CatJunctions);
        table.setUndoStack(h.canvas->undoStack());
        auto cell = [&](const QString &tag) { return table.index(0, columnFor(table, tag)); };
        const auto initial = h.state("J1");
        for (const auto &key : nodecoupling2d::paramKeys()) {
            if (key == "SPREAD" || key == "TAILWATER_RELAX") continue;
            const auto idx = cell("node_2d_param_" + key);
            QVERIFY2(idx.isValid(), qPrintable(key));
            // J1 is a MANHOLE: its own keys are editable and blank, the inlet keys locked.
            const bool applies = nodecoupling2d::keyApplies(nodecoupling2d::Manhole, key);
            QCOMPARE(bool(table.flags(idx) & Qt::ItemIsEditable), applies);
            if (applies)
                QVERIFY(!table.data(idx).isValid() || table.data(idx).toString().isEmpty());
            QCOMPARE(table.headerData(idx.column(), Qt::Horizontal, openswmmvis::AttributeGroupRole)
                         .toString(),
                     QString("2D Coupling"));
            QVERIFY(table.headerData(idx.column(), Qt::Horizontal)
                        .toString()
                        .startsWith(nodecoupling2d::keyLabel(key)));
        }
        QVERIFY(table.setData(cell("node_2d_param_D"), "0.24"));
        QCOMPARE(h.state("J1").params.value("D"), QString("0.24"));
        QCOMPARE(table.data(cell("node_2d_param_D")).toDouble(), 0.24);
        h.canvas->undoStack()->undo();
        QCOMPARE(h.state("J1"), initial); // blank/inherited state is restored exactly
        h.canvas->undoStack()->redo();
        QVERIFY(table.setData(cell("node_2d_param_LAW"), "weir_orifice"));
        QVERIFY(table.setData(cell("node_2d_param_COEFFS"), "RUBINATO2017"));
        const auto geometry = h.state("J1");
        const int depth = h.canvas->undoStack()->count();
        QVERIFY(!table.setData(cell("node_2d_param_D"), "-2"));
        QVERIFY(!table.setData(cell("node_2d_param_D"), "nan"));
        QVERIFY(!table.setData(cell("node_2d_param_LID_OPEN_FRACTION"), "1.1"));
        QVERIFY(!table.setData(cell("node_2d_param_LAW"), "bad"));
        QVERIFY(!table.setData(cell("node_2d_coupling_type"), "OUTFALL"));
        QVERIFY(!table.setData(cell("node_2d_coupleable"), "perhaps"));
        QCOMPARE(h.canvas->undoStack()->count(), depth);
        QCOMPARE(h.state("J1"), geometry);
        QVERIFY(table.setData(cell("node_2d_coupleable"), "no"));
        QCOMPARE(table.data(cell("node_2d_coupleable")).toString(), QString("NO"));
        QVERIFY(h.state("J1").params.isEmpty());
        h.canvas->undoStack()->undo();
        QCOMPARE(h.state("J1"), geometry);
        QVERIFY(table.setData(cell("node_2d_coupling_type"), "GRATE"));
        QVERIFY(h.state("J1").params.isEmpty());
        h.canvas->undoStack()->undo();
        QCOMPARE(h.state("J1"), geometry);
        QVERIFY(table.setData(cell("node_2d_param_D"), ""));
        QVERIFY(!h.state("J1").params.contains("D"));
        h.canvas->undoStack()->undo();
        QCOMPARE(h.state("J1"), geometry);

        table.setSource(h.layer, SWMMModelLayer::CatOutfalls);
        QVERIFY(cell("node_2d_param_SPREAD").isValid());
        QVERIFY(cell("node_2d_param_TAILWATER_RELAX").isValid());
        QVERIFY(!cell("node_2d_param_D").isValid());
        QVERIFY(table.setData(cell("node_2d_param_SPREAD"), "0"));
        QVERIFY(!(table.flags(cell("node_2d_param_TAILWATER_RELAX")) & Qt::ItemIsEditable));
        QVERIFY(!table.setData(cell("node_2d_param_TAILWATER_RELAX"), "10"));
        QVERIFY(table.setData(cell("node_outfall_type"), 1));
        QVERIFY(table.flags(cell("node_2d_param_TAILWATER_RELAX")) & Qt::ItemIsEditable);
        QVERIFY(table.setData(cell("node_2d_param_TAILWATER_RELAX"), "10"));
        QCOMPARE(h.state("O1").params.value("TAILWATER_RELAX"), QString("10"));
        QVERIFY(table.setData(cell("node_outfall_type"), 0));
        QVERIFY(!(table.flags(cell("node_2d_param_TAILWATER_RELAX")) & Qt::ItemIsEditable));
        QVERIFY(table.flags(cell("node_2d_param_SPREAD")) & Qt::ItemIsEditable);
        QCOMPARE(h.state("O1").params.value("TAILWATER_RELAX"), QString("10"));
        QVERIFY(!table.setData(cell("node_2d_param_TAILWATER_RELAX"), "20"));
        QString bulkError;
        QVERIFY(!table.applyScalarEdits({QString("O1")}, {{"2D TAILWATER_RELAX", "20"}},
                                         h.canvas->undoStack(), &bulkError));
        QVERIFY(!bulkError.isEmpty());
        QCOMPARE(h.state("O1").params.value("TAILWATER_RELAX"), QString("10"));
        h.canvas->undoStack()->undo();
        QVERIFY(table.flags(cell("node_2d_param_TAILWATER_RELAX")) & Qt::ItemIsEditable);
        QCOMPARE(h.state("O1").params.value("TAILWATER_RELAX"), QString("10"));
        h.canvas->undoStack()->redo();
        QVERIFY(!(table.flags(cell("node_2d_param_TAILWATER_RELAX")) & Qt::ItemIsEditable));
        for (const auto category : {SWMMModelLayer::CatStorage, SWMMModelLayer::CatDividers}) {
            table.setSource(h.layer, category);
            for (const auto &key : nodecoupling2d::paramKeys()) {
                if (key == "SPREAD" || key == "TAILWATER_RELAX") continue;
                QVERIFY2(columnFor(table, "node_2d_param_" + key) >= 0, qPrintable(key));
            }
        }
    }

    // The sealed-lid blowout duration is a clock token on the lidded structures: the table
    // shows the text (not a number), stores the engine's HH:MM:SS form, refuses a negative or
    // malformed duration, blank restores the 2D option, outfalls have no such column, and an
    // OPEN structure (no lid) is not offered one.
    void blowoutDurationIsAClockTokenOnExchangeStructures()
    {
        Harness h;
        QVERIFY(h.open());
        SWMMAttributeTableModel table;
        table.setSource(h.layer, SWMMModelLayer::CatJunctions);
        table.setUndoStack(h.canvas->undoStack());
        const auto idx = table.index(0, columnFor(table, "node_2d_param_BLOWOUT_DURATION"));
        QVERIFY(idx.isValid());
        QVERIFY(table.flags(idx) & Qt::ItemIsEditable);
        QVERIFY(table.headerData(idx.column(), Qt::Horizontal)
                    .toString()
                    .startsWith(QStringLiteral("2D Blowout Duration (h:mm:ss)")));
        QVERIFY(table.setData(idx, "12:00:00"));
        QCOMPARE(h.state("J1").params.value("BLOWOUT_DURATION"), QString("12:00:00"));
        QCOMPARE(table.data(idx).toString(), QString("12:00:00"));
        QVERIFY(table.setData(idx, "5400"));
        QCOMPARE(h.state("J1").params.value("BLOWOUT_DURATION"), QString("01:30:00"));
        QVERIFY(table.setData(idx, "0"));
        QCOMPARE(h.state("J1").params.value("BLOWOUT_DURATION"), QString("00:00:00"));
        const auto kept = h.state("J1");
        const int depth = h.canvas->undoStack()->count();
        for (const char *bad : {"-1", "abc", "1:75", "12:00:00x"})
            QVERIFY2(!table.setData(idx, bad), bad);
        QCOMPARE(h.canvas->undoStack()->count(), depth);
        QCOMPARE(h.state("J1"), kept);
        QVERIFY(table.setData(idx, ""));
        QVERIFY(!h.state("J1").params.contains("BLOWOUT_DURATION"));
        h.canvas->undoStack()->undo();
        QCOMPARE(h.state("J1"), kept);
        table.setSource(h.layer, SWMMModelLayer::CatOutfalls);
        QCOMPARE(columnFor(table, "node_2d_param_BLOWOUT_DURATION"), -1);
        QVERIFY(!nodecoupling2d::keyApplies(nodecoupling2d::Outfall, "BLOWOUT_DURATION"));
        QVERIFY(!nodecoupling2d::keyApplies(nodecoupling2d::None, "BLOWOUT_DURATION"));
        QVERIFY(!nodecoupling2d::keyApplies(nodecoupling2d::Open, "BLOWOUT_DURATION"));
        QVERIFY(nodecoupling2d::keyApplies(nodecoupling2d::Open, "AREA"));
        for (const int type :
             {nodecoupling2d::Manhole, nodecoupling2d::Grate, nodecoupling2d::Curb})
            QVERIFY(nodecoupling2d::keyApplies(type, "BLOWOUT_DURATION"));
    }

    void pasteVisibleRowsAndBooleans()
    {
        Harness h;
        QVERIFY(h.open(QDir(QFileInfo(fixturePath()).absolutePath())
                           .filePath("typed_selection_fixture.inp")));
        QVERIFY(setProjectLaw(h.layer, "WEIR_ORIFICE")); // diameters are pasteable
        AttributeTablePanel panel;
        panel.setProject(h.layer, nullptr, h.canvas);
        auto *combo = panel.findChild<QComboBox *>();
        QVERIFY(combo);
        for (int i = 0; i < combo->count(); ++i)
            if (combo->itemText(i).startsWith("Junctions")) combo->setCurrentIndex(i);
        auto *view = panel.findChild<QTableView *>();
        auto *table = panel.findChild<SWMMAttributeTableModel *>();
        QVERIFY(view && table);
        QVERIFY(view->model()->rowCount() >= 2);
        // Sorting must not redirect subsequent writes in the same paste.
        const int flag = columnFor(*table, "node_2d_coupleable");
        const int diameter = columnFor(*table, "node_2d_param_D");
        view->sortByColumn(0, Qt::DescendingOrder);
        const QString first = view->model()->index(0, 0).data().toString();
        const QString second = view->model()->index(1, 0).data().toString();
        view->setCurrentIndex(view->model()->index(0, flag));
        view->selectionModel()->select(view->model()->index(1, flag),
                                       QItemSelectionModel::Select | QItemSelectionModel::Rows);
        const int depth = h.canvas->undoStack()->count();
        QString error;
        QVERIFY2(panel.pasteText("no\r\n", &error), qPrintable(error));
        QCOMPARE(h.state(first).type, int(nodecoupling2d::None));
        QCOMPARE(h.state(second).type, int(nodecoupling2d::None));
        QCOMPARE(h.canvas->undoStack()->count(), depth + 1);
        h.canvas->undoStack()->undo();
        QVERIFY(!h.state(first).authored);
        QVERIFY(!h.state(second).authored);
        view->clearSelection();
        view->setCurrentIndex(view->model()->index(0, diameter));
        // The next visible column is the weir perimeter, which a MANHOLE does not use:
        // the block is refused before any cell is written.
        QVERIFY(!panel.pasteText("0.24\t0.75\n0.3\t0.9\n", &error));
        QVERIFY2(error.contains("read-only"), qPrintable(error));
        QVERIFY(!h.state(first).authored);
        QVERIFY2(panel.pasteText("0.24\n0.3\n", &error), qPrintable(error));
        QCOMPARE(h.state(first).params.value("D"), QString("0.24"));
        QCOMPARE(h.state(second).params.value("D"), QString("0.3"));
        h.canvas->undoStack()->undo();
        QVERIFY(!h.state(first).authored);
        QVERIFY(!h.state(second).authored);
        // A rejected node-specific value is reported; accepted cells remain undoable.
        QVERIFY(!panel.pasteText("0.24\n-1", &error));
        QVERIFY(error.contains("rejected"));
        QCOMPARE(h.state(first).params.value("D"), QString("0.24"));
        QVERIFY(!h.state(second).authored);
        h.canvas->undoStack()->undo();
        QVERIFY(!h.state(first).authored);
        // The actual keyboard path handles one value and leaves other rows alone.
        view->clearSelection();
        view->setCurrentIndex(view->model()->index(0, flag));
        QApplication::clipboard()->setText("No");
        QTest::keyClick(view, Qt::Key_V, Qt::ControlModifier);
        QCOMPARE(h.state(first).type, int(nodecoupling2d::None));
        QVERIFY(h.state(second).type != nodecoupling2d::None);
        QVERIFY(!panel.pasteText("perhaps", &error));
        QVERIFY(!error.isEmpty());
        QVERIFY(panel.pasteText("YES", &error));
        QVERIFY(!h.state(first).authored);
        const QString evidence = qEnvironmentVariable("SWMMVIS_COUPLING_QA");
        if (!evidence.isEmpty()) {
            for (int c = 1; c < table->columnCount(); ++c)
                view->setColumnHidden(c, !table->columnSpecs()[c].setter.startsWith("node_2d_"));
            panel.resize(1600, 520);
            panel.show();
            QTest::qWait(50);
            QVERIFY(panel.grab().save(QDir(evidence).filePath("node-coupling-table.png")));
        }
    }

    // Staged bulk edits change nothing until applied; Apply is one undo step
    // and undo restores the class defaults exactly.
    /** @brief Verify staged coupleable edits leave engine state untouched until one undoable Apply, then undo restores unauthored class defaults. */
    void selectorAppliesAsOneUndoStep()
    {
        Harness h;
        QVERIFY(h.open());
        NodeCouplingTableModel model;
        model.load(h.layer);
        const int j1 = model.rowOf(QStringLiteral("J1"));
        QVERIFY(j1 >= 0);
        const auto before = h.state(QStringLiteral("J1"));
        QVERIFY(!before.authored);
        QCOMPARE(before.type, int(nodecoupling2d::Manhole));
        const int all = model.rowCount();
        QCOMPARE(model.coupleableCount(), all); // no inlet / virtual junctions

        model.setCoupleable({j1}, false);
        QCOMPARE(model.coupleableCount(), all - 1);
        QCOMPARE(h.state(QStringLiteral("J1")), before); // staged only

        const int depth = h.canvas->undoStack()->count();
        QString error;
        QVERIFY2(
            h.layer->pushNodeCoupling2DEdits(model.changedStates(), QStringLiteral("t"), &error),
            qPrintable(error));
        QCOMPARE(h.canvas->undoStack()->count(), depth + 1);
        QCOMPARE(h.state(QStringLiteral("J1")).type, int(nodecoupling2d::None));
        QVERIFY(h.state(QStringLiteral("J1")).authored);

        h.canvas->undoStack()->undo();
        QCOMPARE(h.state(QStringLiteral("J1")), before);
        h.canvas->undoStack()->redo();
        QCOMPARE(h.state(QStringLiteral("J1")).type, int(nodecoupling2d::None));
    }

    // A type the node class may not take is refused before anything is
    // written; a structure type change drops the old structure's parameters.
    /** @brief Verify illegal class/type changes refuse before history writes and a valid structure switch discards parameters belonging to the previous type. */
    void illegalTypesAreRefusedAndParametersFollowTheType()
    {
        Harness h;
        QVERIFY(h.open());
        nodecoupling2d::State s = h.state(QStringLiteral("J1"));
        s.authored = true;
        s.type = nodecoupling2d::Outfall;
        const int depth = h.canvas->undoStack()->count();
        QString error;
        QVERIFY(!h.layer->pushNodeCoupling2DEdits({s}, QStringLiteral("t"), &error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(h.canvas->undoStack()->count(), depth);

        NodeCouplingTableModel model;
        model.load(h.layer);
        const int j1 = model.rowOf(QStringLiteral("J1"));
        model.setType({j1}, nodecoupling2d::Outfall); // not allowed: ignored
        QVERIFY(model.changedStates().isEmpty());
        model.setType({j1}, nodecoupling2d::Grate);
        auto staged = model.changedStates();
        QCOMPARE(staged.size(), 1);
        staged[0].params.insert(QStringLiteral("AREA"), QStringLiteral("0.18"));
        QVERIFY(h.layer->pushNodeCoupling2DEdits(staged, QStringLiteral("t"), &error));
        QCOMPARE(h.state(QStringLiteral("J1")).params.value(QStringLiteral("AREA")),
                 QStringLiteral("0.18"));
        model.load(h.layer);
        model.setType({j1}, nodecoupling2d::Manhole);
        QVERIFY(model.changedStates().value(0).params.isEmpty());
    }

    // The GUI save path keeps [2D_NODE_COUPLING] (the engine writes it in
    // the main file; the mesh writer must not strip it) — Save As, reopen,
    // read the same states back. Files land in tests/output/nodecoupling2d_edits.
    /** @brief Verify authored grate area/perimeter and the 2D_NODE_COUPLING section survive real Save As and project reload in retained output. */
    void couplingSurvivesSaveAndReopen()
    {
        const QString dir = QStringLiteral(SWMMVIS_NODECOUPLING_OUTPUT_DIR);
        QVERIFY(QDir().mkpath(dir));
        const QString saved = QDir(dir).filePath(QStringLiteral("mini_2d_coupling.inp"));
        QFile::remove(saved);
        nodecoupling2d::State j1, outfall;
        {
            Harness h;
            QVERIFY(h.open());
            j1 = h.state(QStringLiteral("J1"));
            j1.authored = true;
            j1.type = nodecoupling2d::Grate;
            j1.params = {{QStringLiteral("AREA"), QStringLiteral("0.18")},
                         {QStringLiteral("PERIMETER"), QStringLiteral("1.8")}};
            QString error;
            QVERIFY2(h.layer->pushNodeCoupling2DEdits({j1}, QStringLiteral("t"), &error),
                     qPrintable(error));
            SWMMAttributeTableModel table;
            table.setSource(h.layer, SWMMModelLayer::CatJunctions);
            table.setUndoStack(h.canvas->undoStack());
            // The node's own law comes first: it opens the weir-orifice keys.
            QVERIFY(table.setData(table.index(0, columnFor(table, "node_2d_param_LAW")),
                                  "WEIR_ORIFICE"));
            const QMap<QString, QString> values = {{"H_EPS", "0.03"},
                                                   {"CHAMBER_AREA", "0.05"},
                                                   {"LID_OPEN_FRACTION", "0.8"},
                                                   {"CREST", "MAX"},
                                                   {"COEFFS", "RUBINATO2017_LOWER"},
                                                   {"CW", "0.5"},
                                                   {"CSW", "0.055"},
                                                   {"COI", "0.16"},
                                                   {"COO", "0.159"}};
            for (auto it = values.cbegin(); it != values.cend(); ++it)
                QVERIFY2(table.setData(table.index(0, columnFor(table, "node_2d_param_" + it.key())),
                                       it.value()), qPrintable(it.key()));
            j1 = h.state("J1");
            table.setSource(h.layer, SWMMModelLayer::CatOutfalls);
            auto cell = [&](const QString &tag) { return table.index(0, columnFor(table, tag)); };
            QVERIFY(table.setData(cell("node_outfall_type"), 1));
            QVERIFY(table.setData(cell("node_2d_param_TAILWATER_RELAX"), "12.5"));
            QVERIFY(table.setData(cell("node_2d_param_SPREAD"), "2"));
            QVERIFY(table.setData(cell("node_outfall_type"), 0));
            outfall = h.state("O1");
            QVERIFY2(h.window->saveAs(saved, &error), qPrintable(error));
        }
        QFile f(saved);
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QString text = QString::fromUtf8(f.readAll());
        QVERIFY2(text.contains(QStringLiteral("[2D_NODE_COUPLING]")), qPrintable(saved));

        OpenSWMMVisWorkspace *ws = OpenSWMMVisWorkspace::newInstance(QString(), nullptr);
        auto *window = new SWMMVisProjectWindow(ws, saved, nullptr);
        QList<QString> warnings, errors;
        QVERIFY(window->loadModel(warnings, errors));
        nodecoupling2d::State back;
        QVERIFY(window->modelLayer()->nodeCoupling2D(QStringLiteral("J1"), &back));
        QCOMPARE(back, j1);
        QVERIFY(window->modelLayer()->nodeCoupling2D(QStringLiteral("O1"), &back));
        QCOMPARE(back, outfall);
        SWMMAttributeTableModel table;
        table.setSource(window->modelLayer(), SWMMModelLayer::CatOutfalls);
        const auto relax = table.index(0, columnFor(table, "node_2d_param_TAILWATER_RELAX"));
        QVERIFY(!(table.flags(relax) & Qt::ItemIsEditable));
        QCOMPARE(table.data(relax, Qt::EditRole).toString(), QString("12.5"));
        delete window;
        delete ws;
    }
};

QTEST_MAIN(TestNodeCoupling2DEdits)
#include "test_nodecoupling2d_edits.moc"
