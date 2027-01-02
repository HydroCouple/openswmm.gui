/**
 * @file      test_groundwaterpages.cpp
 * @brief     Features and Chemistry of the Groundwater dock write the rows the tables write.
 *
 * Files land under SWMMVIS_GROUNDWATER_PANEL_OUTPUT/<test>.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "groundwaterpanelfixture.h"

#include "assignment/groundwaterreactionlaws.h"
#include "io/mesh2dlivevariables.h"
#include "ui/dialogs/mesh2daquifermodel.h"
#include "ui/dialogs/mesh2dgroundwaterdialog.h"
#include "ui/dialogs/mesh2dgwsourcemodel.h"
#include "ui/dialogs/reactionsystemeditordialog.h"
#include "ui/panels/groundwaterchemistrypage.h"
#include "ui/panels/groundwaterfeaturespage.h"
#include "ui/widgets/reactionexpressionedit.h"

#include <openswmm/engine/openswmm_reactions.h>
#include <QListWidget>
#include <QTableView>
#include <QTabWidget>
#include <limits>
#include <vector>

using namespace groundwatertest;
using openswmmvis::ui::GroundwaterChemistryPage;
using openswmmvis::ui::GroundwaterFeaturesPage;
using openswmmvis::ui::Mesh2DAquiferBoundaryModel;
using openswmmvis::ui::Mesh2DAquiferNodeModel;
using openswmmvis::ui::Mesh2DGwSourceModel;
using openswmmvis::ui::Mesh2DSectionRowModel;

namespace
{
const QByteArray kCoordinates = "[COORDINATES]\nJ1 15 15\nO1 35 25\n";

struct Page {
    Fixture f;
    GroundwaterFeaturesPage page;
    QString error;
    bool open()
    {
        f.extra = kCoordinates;
        if (!f.open())
            return false;
        QObject::connect(&page, &GroundwaterFeaturesPage::message, &page,
                         [this](const QString &text, bool failed) { error = failed ? text : ""; });
        page.setContext(&f.model, &f.canvas, f.mesh, &f.selection, &f.units);
        page.refresh({});
        return true;
    }
    /*! The text of the table the 2D Groundwater window shows, read fresh from the engine. */
    template <class Model> QStringList table() const
    {
        Model model;
        model.load(f.model.engine());
        QStringList out;
        for (int r = 0; r < model.rowCount(); ++r) {
            QStringList row;
            for (int c = 0; c < model.columnCount(); ++c)
                row << model.index(r, c).data(Qt::DisplayRole).toString();
            out << row.join('|');
        }
        return out;
    }
    /*! Undo every step and check that the table is back to \p before, then redo to \p after. */
    template <class Model> void checkUndo(const QStringList &before, const QStringList &after)
    {
        auto *stack = f.canvas.undoStack();
        while (stack->canUndo())
            stack->undo();
        QCOMPARE(table<Model>(), before);
        while (stack->canRedo())
            stack->redo();
        QCOMPARE(table<Model>(), after);
    }
};

/*! The Chemistry page on a model that carries bulk species X and Y in groundwater. */
struct Chemistry {
    Fixture f;
    GroundwaterChemistryPage page;
    QString error;
    bool open()
    {
        f.reactions = "[REACTION_SPECIES]\nBULK X MG\nBULK Y MG\nWALL W MG\n"
                      "[REACTION_PIPES]\nRATE X 0\nRATE Y 0\nRATE W 0\n";
        f.extra = "[PROCESS_COMPONENTS]\norg.hydrocouple.openswmm.reactions config=quality.rxn\n\n"
                  "[GW_TRANSPORT_OPTIONS]\nTRANSPORT_POLLUTANTS YES\nTRANSPORT_MSX YES\n";
        if (!f.open())
            return false;
        QObject::connect(&page, &GroundwaterChemistryPage::message, &page,
                         [this](const QString &text, bool failed) { error = failed ? text : ""; });
        page.setContext(&f.model, &f.canvas, f.mesh);
        page.setTarget({1, "SAND", "SAND", {}});
        page.refresh({});
        page.setSpecies("X");
        return page.species() == "X";
    }
    QString text() const
    {
        int need = 0;
        if (swmm_reactions_serialize(f.model.engine(), nullptr, 0, &need) != SWMM_OK || need <= 1)
            return {};
        std::vector<char> buffer(need);
        swmm_reactions_serialize(f.model.engine(), buffer.data(), need, &need);
        return QString::fromUtf8(buffer.data());
    }
    QList<Mesh2DSectionRowModel::Row> rows(Mesh2DSectionRowModel::Section section) const
    {
        Mesh2DSectionRowModel model(section);
        model.load(f.model.engine());
        return model.loadedRows();
    }
};
} // namespace

class TestGroundwaterPages : public QObject
{
    Q_OBJECT
private slots:
    void wells()
    {
        Page p;
        QVERIFY(p.open());
        const auto before = p.table<Mesh2DGwSourceModel>();
        QVERIFY2(p.page.addWell(QPointF(25, 5)), qPrintable(p.error));
        QCOMPARE(p.table<Mesh2DGwSourceModel>().size(), 1);
        QCOMPARE(p.page.currentRow(), 0);
        QVERIFY2(p.page.setValue(0, Mesh2DGwSourceModel::ColFlow, "-0.002"), qPrintable(p.error));
        const auto after = p.table<Mesh2DGwSourceModel>();
        QVERIFY2(after[0].contains("-0.002"), qPrintable(after[0]));
        QVERIFY(after[0].contains("25") && after[0].contains("5"));
        // A refused value changes nothing and says why.
        QVERIFY(!p.page.setValue(0, Mesh2DGwSourceModel::ColFlow, "much"));
        QVERIFY(!p.error.isEmpty());
        QCOMPARE(p.table<Mesh2DGwSourceModel>(), after);
        p.checkUndo<Mesh2DGwSourceModel>(before, after);
        QVERIFY(p.page.removeRow(0));
        QCOMPARE(p.table<Mesh2DGwSourceModel>(), before);
    }

    void edgeBoundaries()
    {
        Page p;
        QVERIFY(p.open());
        const auto before = p.table<Mesh2DAquiferBoundaryModel>();
        // Cell 1 is a corner: two of its edges are outer, two are shared.
        QList<QPair<int, int>> all;
        for (int e = 0; e < 4; ++e)
            all << qMakePair(0, e);
        const auto judged = Mesh2DAquiferBoundaryModel::eligibility(p.f.model.engine(), all);
        QCOMPARE(judged.eligible.size(), 2);
        QCOMPARE(judged.interior, 2);
        QVERIFY2(p.page.addBoundaries(all), qPrintable(p.error));
        QCOMPARE(p.table<Mesh2DAquiferBoundaryModel>().size(), 2);
        QVERIFY(p.page.setValue(0, Mesh2DAquiferBoundaryModel::Kind, "HEAD"));
        QVERIFY(p.page.setValue(0, Mesh2DAquiferBoundaryModel::Value, "8.5"));
        p.page.setCurrentRow(0);
        p.page.setKind(GroundwaterFeaturesPage::Wells);
        p.page.focusEdges({judged.eligible[1]}); // the map or a table asks for one edge
        QCOMPARE(p.page.kind(), GroundwaterFeaturesPage::EdgeBoundaries);
        QCOMPARE(p.page.currentRow(), 0); // the two edges touch and are equal: one group
        const auto after = p.table<Mesh2DAquiferBoundaryModel>();
        for (const QString &row : after)
            QVERIFY2(row.contains("HEAD") && row.contains("8.5"), qPrintable(row));
        p.checkUndo<Mesh2DAquiferBoundaryModel>(before, after);
        // The table's own reason is shown when no edge can take one.
        QList<QPair<int, int>> inner;
        for (const auto &edge : all)
            if (!judged.eligible.contains(edge))
                inner << edge;
        QVERIFY(!p.page.addBoundaries(inner));
        QVERIFY2(p.error.contains("2 interior"), qPrintable(p.error));
        QCOMPARE(p.table<Mesh2DAquiferBoundaryModel>(), after);
    }

    /*! Water that may enter needs a concentration for every species; the panel adds them. */
    void boundariesCarrySpecies()
    {
        Chemistry c;
        QVERIFY(c.open());
        c.f.panel.showPart(GroundwaterPanel::Part::Features);
        GroundwaterFeaturesPage &page = *c.f.panel.features();
        const QStringList species =
            Mesh2DAquiferBoundaryModel::inflowSpecies(c.f.model.engine());
        QVERIFY(species.contains("X") && species.contains("Y"));
        const auto rows = [&](const QString &name) {
            Mesh2DAquiferBoundaryModel model;
            model.load(c.f.model.engine());
            QStringList out;
            for (int r = 0; r < model.rowCount(); ++r)
                if (model.index(r, Mesh2DAquiferBoundaryModel::Species).data(Qt::EditRole) == name)
                    out << model.index(r, Mesh2DAquiferBoundaryModel::Kind).data().toString() + ' ' +
                               model.index(r, Mesh2DAquiferBoundaryModel::Value)
                                   .data(Qt::EditRole)
                                   .toString();
            return out;
        };
        const auto edges =
            Mesh2DAquiferBoundaryModel::eligibility(c.f.model.engine(),
                                                    {{0, 0}, {0, 1}, {0, 2}, {0, 3}})
                .eligible;
        QCOMPARE(edges.size(), 2);
        QVERIFY2(page.addBoundaries(edges), qPrintable(c.f.message()));
        QVERIFY2(page.setValue(page.currentRow(), Mesh2DAquiferBoundaryModel::Kind, "HEAD"),
                 qPrintable(c.f.message()));
        QCOMPARE(rows("X"), QStringList({"CONC 0", "CONC 0"}));
        QCOMPARE(rows("Y"), QStringList({"CONC 0", "CONC 0"}));
        QVERIFY2(page.setConcentration(page.currentRow(), "X", 4), qPrintable(c.f.message()));
        QCOMPARE(rows("X"), QStringList({"CONC 4", "CONC 4"}));
        QVERIFY(page.setValue(page.currentRow(), Mesh2DAquiferBoundaryModel::Value, "8.5"));
        QCOMPARE(rows({}), QStringList({"HEAD 8.5", "HEAD 8.5"})); // the whole group
        QCoreApplication::processEvents();
        QVERIFY(c.f.picture("edges", 760));
        QVERIFY(page.removeRow(page.currentRow()));
        QVERIFY(rows({}).isEmpty() && rows("X").isEmpty());
        QVERIFY(page.addWell(QPointF(25, 5)));
        QVERIFY2(page.setConcentration(0, "X", 5), qPrintable(c.f.message()));
        Mesh2DGwSourceModel wells;
        wells.load(c.f.model.engine());
        QCOMPARE(wells.terms(0).size(), 1);
        QCOMPARE(wells.terms(0)[0].species, QString("X"));
        QCOMPARE(wells.terms(0)[0].value, 5.0);
        QVERIFY(page.setConcentration(0, "X", std::numeric_limits<double>::quiet_NaN()));
        wells.load(c.f.model.engine());
        QVERIFY(wells.terms(0).isEmpty());
        QVERIFY(page.setValue(0, Mesh2DGwSourceModel::ColFlow, "-0.005"));
        QCoreApplication::processEvents();
        QVERIFY(c.f.picture("well", 760));
        while (c.f.canvas.undoStack()->canUndo())
            c.f.canvas.undoStack()->undo();
        QVERIFY(rows({}).isEmpty());
    }

    /*! The three windows as the app draws them, for the comparison with their mockups. */
    void windowPictures()
    {
        using openswmmvis::ui::Mesh2DGroundwaterDialog;
        Chemistry c;
        QVERIFY(c.open());
        QVERIFY2(c.page.setLaw("RATE", "-8.0e-6*X"), qPrintable(c.error));
        SWMM_Engine e = c.f.model.engine();
        for (const bool dark : {true, false}) {
            QVERIFY(c.f.picture("panel", 760)); // installs the app's style
            auto *theme = openswmmvis::ui::ThemeManager::instance();
            theme->setMode(dark ? openswmmvis::ui::ThemeManager::Mode::Dark
                                : openswmmvis::ui::ThemeManager::Mode::Light);
            theme->apply();
            const QString name = c.f.dir + (dark ? "/%1_dark.png" : "/%1_light.png");
            Mesh2DGroundwaterDialog settings(e, nullptr, Mesh2DGroundwaterDialog::Page::Options);
            settings.show();
            auto *pages = settings.findChild<QListWidget *>("gwSettingsPages");
            QVERIFY(pages);
            for (int i = 0; i < pages->count(); ++i) {
                pages->setCurrentRow(i);
                QCoreApplication::processEvents();
                QVERIFY(settings.grab().save(name.arg(QString("settings_%1").arg(i + 1))));
            }
            Mesh2DGroundwaterDialog tables(e, nullptr,
                                           Mesh2DGroundwaterDialog::Page::AquiferProperties);
            connect(&tables, &Mesh2DGroundwaterDialog::showOnMapRequested, this, [] {});
            tables.show();
            tables.findChild<QTableView *>("gwZonesTable")->selectRow(1);
            QCoreApplication::processEvents();
            QVERIFY(tables.grab().save(name.arg("tables")));
            OpenSWMMVis::ReactionSystemEditorDialog reactions(e);
            reactions.show();
            auto *tabs = reactions.findChild<QTabWidget *>("rx_tabs");
            auto *scope = reactions.findChild<QAbstractButton *>("rx_scopeGroundwater");
            QVERIFY(tabs && scope);
            for (int i = 0; i < tabs->count(); ++i)
                if (tabs->widget(i)->isAncestorOf(scope))
                    tabs->setCurrentIndex(i);
            for (const char *which : {"rx_scopePipe", "rx_scopeGroundwater"}) {
                reactions.findChild<QAbstractButton *>(which)->click();
                QCoreApplication::processEvents();
                QVERIFY(reactions.grab().save(name.arg(which)));
            }
        }
    }

    void nodeBeds()
    {
        Page p;
        QVERIFY(p.open());
        const auto before = p.table<Mesh2DAquiferNodeModel>();
        QVERIFY2(p.page.addNodeBed("J1"), qPrintable(p.error));
        const int row = p.page.currentRow();
        // A conductivity needs a thickness; the panel says which one to enter first.
        QVERIFY(!p.page.setValue(row, Mesh2DAquiferNodeModel::ColKc, "2.5"));
        QVERIFY2(p.error.contains("thickness first"), qPrintable(p.error));
        QVERIFY2(p.page.setValue(row, Mesh2DAquiferNodeModel::ColDc, "0.5"), qPrintable(p.error));
        QVERIFY2(p.page.setValue(row, Mesh2DAquiferNodeModel::ColKc, "2.5"), qPrintable(p.error));
        const auto after = p.table<Mesh2DAquiferNodeModel>();
        QCOMPARE(after.size(), before.size() + 1);
        QVERIFY(after.last().startsWith("J1"));
        QVERIFY(!p.page.addNodeBed("J1")); // one bed for each node
        QCOMPARE(p.table<Mesh2DAquiferNodeModel>(), after);
        p.checkUndo<Mesh2DAquiferNodeModel>(before, after);
    }

    void conduitLinks()
    {
        Page p;
        QVERIFY(p.open());
        const auto count = [&] {
            int n = -1;
            swmm_gw2d_link_count(p.f.model.engine(), &n);
            return n;
        };
        QCOMPARE(count(), 0);
        QVERIFY2(p.page.addConduitLinks({"C1"}), qPrintable(p.error));
        QCOMPARE(count(), 1);
        QVERIFY(!p.page.addConduitLinks({"C1"})); // it has a row
        QVERIFY(!p.page.addConduitLinks({}));
        p.f.canvas.undoStack()->undo();
        QCOMPARE(count(), 0);
        p.f.canvas.undoStack()->redo();
        QCOMPARE(count(), 1);
    }

    void lockedIsReadOnly()
    {
        Page p;
        QVERIFY(p.open());
        p.page.refresh("2D groundwater is off.");
        QVERIFY(!p.page.addWell(QPointF(25, 5)));
        QCOMPARE(p.error, QString("2D groundwater is off."));
        QCOMPARE(p.table<Mesh2DGwSourceModel>().size(), 0);
        QVERIFY(!p.page.findChild<QPushButton *>("gwFeaturePlace")->isEnabled());
    }

    void reactionOfOneZone()
    {
        Chemistry c;
        QVERIFY(c.open());
        const QString before = c.text();
        QVERIFY2(c.page.setLaw("RATE", "-0.01*X"), qPrintable(c.error));
        auto laws = subsurfaceLaws(c.text());
        QCOMPARE(laws.size(), 1);
        QCOMPARE(laws[0].scope, 1); // SAND only
        QCOMPARE(laws[0].tag, QString("SAND"));
        QCOMPARE(laws[0].species, QString("X"));
        const QString after = c.text();
        // Cells with rows of their own get one law each; the tag's law stays.
        c.page.setTarget({2, {}, "Cells 1, 8", {0, 7}});
        c.page.setPart(SubsurfaceLaw::Unsaturated);
        QVERIFY2(c.page.setLaw("RATE", "-0.02*X"), qPrintable(c.error));
        QCOMPARE(subsurfaceLaws(c.text()).size(), 3);
        QVERIFY(c.page.setLaw({}, {}));
        QCOMPARE(subsurfaceLaws(c.text()), laws);
        // A wall species is refused with the engine's reason, and nothing changes.
        c.page.setTarget({1, "SAND", "SAND", {}});
        c.page.setPart(SubsurfaceLaw::Saturated);
        QVERIFY(!c.page.setLaw("RATE", "-0.01*W"));
        QVERIFY(!c.error.isEmpty());
        QCOMPARE(c.text(), after);
        while (c.f.canvas.undoStack()->canUndo())
            c.f.canvas.undoStack()->undo();
        QCOMPARE(c.text(), before);
    }

    void chemistryRowsOfOneZone()
    {
        using Section = Mesh2DSectionRowModel::Section;
        Chemistry c;
        QVERIFY(c.open());
        QVERIFY2(c.page.setValue(Section::GwParams, 4, 2.5), qPrintable(c.error));
        QCOMPARE(c.rows(Section::GwParams).size(), 1);
        QCOMPARE(c.rows(Section::GwParams)[0].tag, QString("SAND"));
        QCOMPARE(c.rows(Section::GwParams)[0].values[4], 2.5);
        QCOMPARE(c.rows(Section::GwParams)[0].values[5], 0.1); // the default is kept
        QVERIFY2(c.page.setValue(Section::GwSorption, 0, 0.4), qPrintable(c.error));
        QCOMPARE(c.rows(Section::GwSorption)[0].values[0], 0.4);
        QVERIFY2(c.page.setValue(Section::GwInitialQuality, 0, 7), qPrintable(c.error));
        QCOMPARE(c.rows(Section::GwInitialQuality).size(), 1);
        QCOMPARE(c.rows(Section::GwInitialQuality)[0].zone, 0);
        // Blank gives the zone's row up.
        QVERIFY(c.page.setValue(Section::GwInitialQuality, 0,
                                std::numeric_limits<double>::quiet_NaN()));
        QCOMPARE(c.rows(Section::GwInitialQuality).size(), 0);
        QVERIFY(!c.page.setValue(Section::GwParams, 4, -1));
        QVERIFY(!c.error.isEmpty());
        QCOMPARE(c.rows(Section::GwParams)[0].values[4], 2.5);
        while (c.f.canvas.undoStack()->canUndo())
            c.f.canvas.undoStack()->undo();
        QCOMPARE(c.rows(Section::GwParams).size(), 0);
        QCOMPARE(c.rows(Section::GwSorption).size(), 0);
    }

    void dockShowsOnePart()
    {
        using Part = GroundwaterPanel::Part;
        Chemistry c;
        QVERIFY(c.open());
        GroundwaterPanel &panel = c.f.panel;
        const auto shown = [&panel](const char *name) {
            return panel.findChild<QWidget *>(name)->isVisibleTo(&panel);
        };
        panel.setCurrentZone(c.f.zoneNamed("SAND"));
        panel.showPart(Part::Chemistry);
        QVERIFY(!panel.chemistry()->isHidden() && panel.features()->isHidden());
        QVERIFY(!shown("gwPanelZones") && !shown("gwPanelZoneBody"));
        QVERIFY(shown("gwChemZone_0")); // the zones as chips choose whose chemistry is shown
        panel.chemistry()->setSpecies("X");
        QVERIFY(panel.chemistry()->setLaw("RATE", "-0.01*X"));
        QCOMPARE(subsurfaceLaws(c.text())[0].tag, QString("SAND"));
        // Another zone has no law of its own, whether chosen by its chip or on the map.
        const auto remove = [&] {
            return panel.chemistry()->findChild<QAction *>("gwChemRemoveLaw");
        };
        QVERIFY(remove() && remove()->isEnabled());
        c.f.select({4});
        QCOMPARE(panel.currentZone(), c.f.zoneNamed("CLAY"));
        QVERIFY(!remove());
        QVERIFY(panel.chemistry()->setValue(Mesh2DSectionRowModel::Section::GwParams, 4, 3));
        QCOMPARE(c.rows(Mesh2DSectionRowModel::Section::GwParams)[0].tag, QString("CLAY"));
        panel.findChild<QAbstractButton *>(QString("gwChemZone_%1").arg(c.f.zoneNamed("SAND")))
            ->click();
        QCOMPARE(panel.currentZone(), c.f.zoneNamed("SAND"));
        // Add opens an empty row, which is stored once a law is typed.
        panel.chemistry()->setSpecies("Y");
        panel.chemistry()->findChild<QPushButton *>("gwChemSetLaw")->click();
        auto *draft = panel.chemistry()->findChild<openswmmvis::ui::ReactionExpressionEdit *>(
            "gwChemExpression_Y");
        QVERIFY(draft);
        QCOMPARE(subsurfaceLaws(c.text()).size(), 1);
        draft->setExpression("0.01*X - 0.002*Y");
        emit draft->editingFinished();
        QTRY_COMPARE(subsurfaceLaws(c.text()).size(), 2);
        QCOMPARE(subsurfaceLaws(c.text())[1].species, QString("Y"));
        panel.chemistry()->setSpecies("X");
        QVERIFY(c.f.picture("chemistry", 860));

        panel.showPart(Part::Features);
        QVERIFY(panel.chemistry()->isHidden() && !panel.features()->isHidden());
        QVERIFY(!shown("gwPanelZones") && !shown("gwChemZone_0"));
        QVERIFY(panel.features()->addWell(QPointF(25, 5)));
        QVERIFY(c.f.picture("features", 760));
        panel.features()->focusEdges({});
        QCOMPARE(panel.features()->kind(), GroundwaterFeaturesPage::EdgeBoundaries);

        panel.showPart(Part::Zones);
        QVERIFY(panel.chemistry()->isHidden() && panel.features()->isHidden());
        QVERIFY(shown("gwPanelZones") && shown("gwPanel_KS"));
    }

    void tagRowsReachCellsWithTheirOwnZone()
    {
        using Part = GroundwaterPanel::Part;
        using Section = Mesh2DSectionRowModel::Section;
        Chemistry c;
        QVERIFY(c.open());
        GroundwaterPanel &panel = c.f.panel;
        GroundwaterChemistryPage &page = *panel.chemistry();
        panel.showPart(Part::Chemistry);
        panel.setCurrentZone(c.f.zoneNamed("SAND"));
        page.setSpecies("X");
        auto *note = page.findChild<QLabel *>("gwChemNote");
        QVERIFY2(note->text().contains("own: 1"), qPrintable(note->text())); // cell 1 has its row
        QVERIFY(page.setValue(Section::GwParams, 4, 2.5));
        QVERIFY(page.setLaw("RATE", "-0.01*X"));
        auto *field = page.findChild<QLineEdit *>(
            QString("gwChem_%1_4").arg(int(Section::GwParams)));
        // Cell 1 carries SAND and cell 8 no tag, so the zone they share takes two values.
        panel.setCurrentZone(c.f.zoneNamed("Cells 1, 8"));
        QCOMPARE(field->placeholderText(), QString("Varies"));
        // One cell alone shows the tag's value, and a row of its own starts from it.
        page.setTarget({2, {}, "Cell 1", {0}, {"SAND"}});
        QCOMPARE(field->placeholderText(), QString("2.5"));
        QVERIFY2(field->toolTip().contains("From tag SAND"), qPrintable(field->toolTip()));
        QVERIFY(page.setValue(Section::GwParams, 5, 0.2));
        const auto rows = c.rows(Section::GwParams);
        QCOMPARE(rows.size(), 2);
        QCOMPARE(rows[1].scope, 2);
        QCOMPARE(rows[1].values[4], 2.5);
        QCOMPARE(rows[1].values[5], 0.2);
    }

    void lawRunsOnlyInItsZone()
    {
        using Section = Mesh2DSectionRowModel::Section;
        Chemistry c;
        QVERIFY(c.open());
        c.page.setTarget({0, {}, "All cells", {}});
        QVERIFY2(c.page.setValue(Section::GwInitialQuality, 0, 8), qPrintable(c.error));
        c.page.setTarget({1, "CLAY", "CLAY", {}});
        QVERIFY2(c.page.setLaw("RATE", "-0.5*X"), qPrintable(c.error));
        SWMM_Engine e = c.f.model.engine();
        int count = 0;
        QCOMPARE(swmm_gw2d_row_count(e, &count), SWMM_OK);
        for (int r = 0; r < count; ++r) // a dry cell has no water to react in
            QCOMPARE(swmm_gw2d_row_set_property(e, r, "HG0", 2), SWMM_OK);
        const auto why = [e] { return QString::fromUtf8(swmm_get_last_error_msg(e)); };
        QVERIFY2(swmm_engine_initialize(e) == SWMM_OK, qPrintable(why()));
        QVERIFY2(swmm_engine_start(e, 0) == SWMM_OK, qPrintable(why()));
        double elapsed = 0;
        QVector<float> x;
        for (int i = 0; i < 100000; ++i) {
            QVERIFY2(swmm_engine_step(e, &elapsed) == SWMM_OK, qPrintable(why()));
            QString error;
            if (elapsed > 0 && elapsed * 24 < 0.5)
                continue;
            const auto frame = openswmmvis::io::captureGroundwaterVariables(e, kCells, &error);
            QVERIFY2(frame, qPrintable(error));
            for (const auto &v : frame->variables)
                if (v.descriptor.species == "X" &&
                    v.descriptor.zone == openswmmvis::io::Mesh2DResultVariable::Zone::Saturated)
                    x = QVector<float>(v.values.cbegin(), v.values.cend());
            break;
        }
        swmm_engine_end(e);
        QCOMPARE(x.size(), kCells);
        qInfo() << "X in saturated soil after half an hour:" << x;
        for (int cell = 0; cell < kCells; ++cell)
            if (tagOf(cell) == "CLAY")
                QVERIFY2(x[cell] < 7.5, qPrintable(QString("cell %1: %2").arg(cell).arg(x[cell])));
        for (int cell : {0, 8, 9, 10, 11}) // away from CLAY, so nothing diluted reaches them
            QVERIFY2(x[cell] > 7.9, qPrintable(QString("cell %1: %2").arg(cell).arg(x[cell])));
    }

    void reactionLawText()
    {
        const QString text = "[TITLE]\nAquifer ; kept\n\n[REACTION_SUBSURFACE]\n"
                             "* SAT A RATE -0.001*A\nTAG \"Made ground\" UNSAT A RATE -0.5 * A\n"
                             "CELL 7 LAYER 2 B FORMULA A + 1\n\n[REACTION_PIPES]\nRATE A -A\n";
        QString error;
        auto laws = subsurfaceLaws(text, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(laws.size(), 3);
        QCOMPARE(laws[1].tag, QString("Made ground"));
        QCOMPARE(laws[1].expression, QString("-0.5 * A"));
        QCOMPARE(laws[2].cell, 6);
        QCOMPARE(laws[2].layer, 2);
        QCOMPARE(withSubsurfaceLaws(text, laws), text); // unchanged laws keep the text
        // Every other section survives a change, a removal and a new section.
        laws[0].expression = "-0.002*A";
        const QString changed = withSubsurfaceLaws(text, laws);
        QCOMPARE(subsurfaceLaws(changed), laws);
        QVERIFY(changed.contains("Aquifer ; kept") && changed.contains("RATE A -A"));
        const QString none = withSubsurfaceLaws(text, {});
        QVERIFY(!none.contains("REACTION_SUBSURFACE"));
        QVERIFY(none.contains("[REACTION_PIPES]\nRATE A -A"));
        QCOMPARE(subsurfaceLaws(withSubsurfaceLaws(none, laws)), laws);
        // A line that cannot be read is reported, never dropped.
        QVERIFY(subsurfaceLaws("[REACTION_SUBSURFACE]\nSOMEWHERE SAT A RATE 1\n", &error).isEmpty());
        QVERIFY(error.contains("SOMEWHERE"));
    }
};

QTEST_MAIN(TestGroundwaterPages)
#include "test_groundwaterpages.moc"
