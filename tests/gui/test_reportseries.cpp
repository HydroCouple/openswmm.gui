/**
 * @file      test_reportseries.cpp
 * @brief     The optional series of [REPORT] SERIES as plot sources: RDII by unit hydrograph
 *            group, pollutant buildup and washoff by land use.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * One run writes its .out and its GeoPackage, and both sources must list and give the same
 * series. The files stay in tests/output/report_series for review.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "layers/swmmresultslayer.h"
#include "plot/gpkgrunlayer.h"
#include "plot/reportseries.h"
#include "plot/swmmoutrunlayer.h"
#include "plugins/extensionresultsreader.h"
#include "scenario_fixture.h"
#include "ui/dialogs/comparisonplotdialog.h"
#include "ui/dialogs/plotvariablepickerdialog.h"
#include "ui/dialogs/statisticsdashboarddialog.h"
#include "ui/dialogs/tabularresultsdialog.h"
#include "ui/widgets/attributepickermenu.h"

#include <QAction>
#include <QAreaSeries>
#include <QChartView>
#include <QComboBox>
#include <QLineEdit>
#include <QMenu>
#include <QRadioButton>
#include <QTableView>
#include <QTableWidget>
#include <QTreeWidget>
#include <QTest>

#include <algorithm>
#include <cmath>

using namespace openswmmvis::plot;

namespace
{
const QString kOutput = QStringLiteral(REPORT_SERIES_OUTPUT);

/// The example with RDII at two nodes and, unless @p request is empty, the series asked for.
QVector<scenario_fixture::Edit> edits(const QString &request)
{
    return {{QStringLiteral("^\\[REPORT\\]\\n"),
             QStringLiteral("[HYDROGRAPHS]\nUH1 RainGage\nUH1 ALL SHORT 0.05 0.5 2\n"
                            "UH1 ALL MEDIUM 0.03 2 2\nUH1 ALL LONG 0.02 4 2\nUH2 RainGage\n"
                            "UH2 ALL SHORT 0.1 1 1\n\n[RDII]\nJ1 UH1 10\nJ1 UH2 5\nJ2 UH1 8\n\n"
                            "[REPORT]\n") +
                 request}};
}

/// The other families, with two LID units on S1, a street inlet on C1 and a storage-free network.
QVector<scenario_fixture::Edit> otherEdits()
{
    return {
        {QStringLiteral("^C1 +TRAPEZOIDAL.*$"), QStringLiteral("C1 STREET StreetA")},
        {QStringLiteral("^\\[REPORT\\]\\n"),
         QStringLiteral("[STREETS]\nStreetA 20.0 0.5 4 0.016 0 0 1\n\n[INLETS]\n"
                        "Grate1 GRATE 2.0 2.0 P_BAR-50\n\n[INLET_USAGE]\nC1 Grate1 J2 1\n\n"
                        "[LID_CONTROLS]\nRG BC\nRG SURFACE 0.5 0 0.1 1 0\n"
                        "RG SOIL 12 0.45 0.2 0.1 5 10 3.5\nRG STORAGE 6 0.75 0.5 0\n\n[LID_USAGE]\n"
                        "S1 RG 1 1000 10 0 20 0\nS1 RG 1 500 10 0 10 0\n\n[REPORT]\n"
                        "SERIES INFLOWS J1 J2\nSERIES NODEBALANCE ALL\nSERIES REGIME ALL\n"
                        "SERIES LINKLOSSES ALL\nSERIES LID ALL\nSERIES INLETS ALL\n"
                        "SERIES SURFACE S1 S2\n")}};
}

ResultDescriptor find(const QVector<ResultDescriptor> &list, const QString &key)
{
    for (const auto &d : list)
        if (d.variableKey == key)
            return d;
    return {};
}

QStringList seriesKeys(const QVector<ResultDescriptor> &list)
{
    QStringList keys;
    for (const auto &d : list)
        if (reportseries::parseKey(d.variableKey).isValid())
            keys.append(d.variableKey);
    keys.sort();
    return keys;
}
} // namespace

class TestReportSeries : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void keysRoundTrip();
    void eachObjectListsItsOwnParts();
    void bothFilesGiveTheSameSeries();
    void partsAddUpToTheWhole();
    void aTailReadContinuesTheSeries();
    void aRunWithoutSeriesListsNone();
    void thePickerNestsTheParts();
    void theMenuHoldsThePartsInSubmenus();
    void partsStackOnOneChart();
    void theTableListsTheParts();
    void theDashboardTotalsTheParts();
    void pluginsReadTheParts();
    void theOtherFamiliesHaveTheirGroups();

private:
    std::unique_ptr<SwmmOutRunLayer> open(const QString &dir);
    std::unique_ptr<SwmmOutRunLayer> mOut;
    std::unique_ptr<GpkgRunLayer> mGpkg;
};

std::unique_ptr<SwmmOutRunLayer> TestReportSeries::open(const QString &dir)
{
    QString error;
    auto file = SwmmOutFile::open(kOutput + dir + QStringLiteral("/run.out"), &error);
    if (!file)
        qWarning() << error;
    return file ? std::make_unique<SwmmOutRunLayer>(file) : nullptr;
}

void TestReportSeries::initTestCase()
{
    for (const bool asks : {true, false}) {
        scenario_fixture::Builder b(kOutput + (asks ? "/on" : "/off"),
                                    QStringLiteral(REPORT_SERIES_MODEL));
        QVERIFY2(b.save(edits(asks ? QStringLiteral("SERIES RDII ALL\nSERIES LANDUSES ALL\n")
                                   : QString())),
                 qPrintable(b.error()));
        QVERIFY2(!b.commit(QStringLiteral("Imported")).isEmpty(), qPrintable(b.error()));
        QVERIFY2(b.run(true), qPrintable(b.error()));
        if (!asks)
            continue;
        const auto state = openswmmvis::history::engine::readState(b.project());
        QVERIFY2(state.ok(), qPrintable(state.error));
        QCOMPARE(state.runs.size(), 1);
        const QString runId = state.runs[0].id;
        mGpkg = std::make_unique<GpkgRunLayer>(b.project(), runId, QStringLiteral("Run A"));
        QVERIFY2(mGpkg->error().isEmpty(), qPrintable(mGpkg->error()));
    }
    mOut = open(QStringLiteral("/on"));
    QVERIFY(mOut);
}

void TestReportSeries::keysRoundTrip()
{
    const reportseries::Part parts[] = {{"NODE", {}, "rdii_inflow"},
                                        {"RDII", "UH:1 %", "rdii_flow_short"},
                                        {"SUBCATCH", {}, "ponded_load:TSS"},
                                        {"COVERAGE", "Low: density", "washoff:Fe:II"},
                                        {"NODE", {}, "inflow_dry_weather"},
                                        {"NODE", {}, "evaporation"},
                                        {"LINK", {}, "evaporation"},
                                        {"LINK", {}, "flow_class"},
                                        {"LID", "RG: a#2", "evaporation"},
                                        {"INLET", "Grate 1", "bypass_flow"},
                                        {"SUBCATCH", {}, "ponded_depth"},
                                        {"LID", "RG#1", "total_inflow"},
                                        {"LID", "RG#1", "surface_infiltration"},
                                        {"LID", "RG#1", "pavement_percolation"},
                                        {"LID", "RG#1", "soil_percolation"}};
    for (const auto &part : parts) {
        const auto d = reportseries::descriptor(part, QStringLiteral("kg"));
        QVERIFY(d.isMeshVariable());
        const auto back = reportseries::parseKey(d.variableKey);
        QCOMPARE(back.objectType, part.objectType);
        QCOMPARE(back.subId, part.subId);
        QCOMPARE(back.variable, part.variable);
        QVERIFY(!d.variableLabel.isEmpty());
        QVERIFY(!reportseries::groupPath(d.variableKey).isEmpty());
    }
    for (const char *other :
         {"pollutant_load:TSS", "groundwater:head", "rdii:UH1:depth", "series:lid:RG#1:froude", ""})
        QVERIFY(!reportseries::parseKey(QString::fromLatin1(other)).isValid());
}

void TestReportSeries::eachObjectListsItsOwnParts()
{
    const auto j1 = seriesKeys(mOut->resultDescriptorsFor(ObjectRef::forNode("J1")));
    QCOMPARE(j1.size(), 1 + 2 * 4); // the inflow, then two groups of four
    QCOMPARE(seriesKeys(mOut->resultDescriptorsFor(ObjectRef::forNode("J2"))).size(), 1 + 4);
    QCOMPARE(seriesKeys(mOut->resultDescriptorsFor(ObjectRef::forNode("J5"))).size(), 1);
    QCOMPARE(seriesKeys(mOut->resultDescriptorsFor(ObjectRef::forLink("C1"))).size(), 0);
    // Buildup, washoff and ponded load of the whole, then buildup and washoff of each land use.
    QCOMPARE(seriesKeys(mOut->resultDescriptorsFor(ObjectRef::forSubcatch("S2"))).size(), 3 + 4);
    QCOMPARE(seriesKeys(mOut->resultDescriptorsFor(ObjectRef::forSubcatch("S7"))).size(), 3);

    const auto all = mOut->resultDescriptorsFor(ObjectRef::forNode("J1"));
    QCOMPARE(find(all, "rdii::rdii_inflow").variableUnits, QStringLiteral("ft³/s"));
    const auto lu = mOut->resultDescriptorsFor(ObjectRef::forSubcatch("S2"));
    QCOMPARE(find(lu, "landuse:Residential_1:washoff:TSS").variableUnits, QStringLiteral("lbs/s"));
    QCOMPARE(find(lu, "landuse:Residential_1:buildup:TSS").variableUnits, QStringLiteral("lbs"));
}

void TestReportSeries::bothFilesGiveTheSameSeries()
{
    int compared = 0;
    for (const auto &ref : {ObjectRef::forNode("J1"), ObjectRef::forNode("J2"),
                            ObjectRef::forNode("J5"), ObjectRef::forSubcatch("S2"),
                            ObjectRef::forSubcatch("S4"), ObjectRef::forSubcatch("S7")}) {
        const auto out = mOut->resultDescriptorsFor(ref);
        const auto gpkg = mGpkg->resultDescriptorsFor(ref);
        QCOMPARE(seriesKeys(gpkg), seriesKeys(out));
        for (const auto &d : out) {
            if (!reportseries::parseKey(d.variableKey).isValid() && !d.isSpecies())
                continue;
            SeriesData a, b;
            mOut->getSeriesAt(ref, d, a);
            mGpkg->getSeriesAt(ref, d, b);
            QVERIFY2(a.ok, qPrintable(d.variableKey + ": " + a.errorMessage));
            QVERIFY2(b.ok, qPrintable(d.variableKey + ": " + b.errorMessage));
            if (!d.isSpecies())
                QCOMPARE(find(gpkg, d.variableKey).variableUnits, d.variableUnits);
            QCOMPARE(b.values.size(), a.values.size());
            QCOMPARE(int(a.values.size()), mOut->periodCount());
            for (std::size_t i = 0; i < a.values.size(); ++i) {
                QVERIFY(std::fabs(a.values[i] - b.values[i]) <=
                        1e-6 * std::max(1.0, std::fabs(a.values[i])));
                QVERIFY(std::fabs(a.timesJulian[i] - b.timesJulian[i]) < 1e-8);
            }
            ++compared;
        }
    }
    QVERIFY(compared > 25);
}

void TestReportSeries::partsAddUpToTheWhole()
{
    const auto values = [&](const ObjectRef &ref, const char *key) {
        SeriesData s;
        mOut->getSeriesAt(ref, find(mOut->resultDescriptorsFor(ref), QString::fromLatin1(key)), s);
        return s.values;
    };
    const auto check = [&](const ObjectRef &ref, const char *whole,
                           const QList<const char *> &parts) {
        const auto total = values(ref, whole);
        std::vector<double> sum(total.size(), 0.0);
        for (const char *part : parts) {
            const auto v = values(ref, part);
            if (v.size() != total.size())
                return false;
            for (std::size_t i = 0; i < v.size(); ++i)
                sum[i] += v[i];
        }
        double peak = 0.0, off = 0.0;
        for (std::size_t i = 0; i < total.size(); ++i) {
            peak = std::max(peak, std::fabs(total[i]));
            off = std::max(off, std::fabs(total[i] - sum[i]));
        }
        return peak > 0.0 && off <= 1e-5 * peak;
    };
    QVERIFY(check(ObjectRef::forNode("J1"), "rdii::rdii_inflow",
                  {"rdii:UH1:rdii_flow", "rdii:UH2:rdii_flow"}));
    QVERIFY(check(
        ObjectRef::forNode("J1"), "rdii:UH1:rdii_flow",
        {"rdii:UH1:rdii_flow_short", "rdii:UH1:rdii_flow_medium", "rdii:UH1:rdii_flow_long"}));
    QVERIFY(check(ObjectRef::forSubcatch("S2"), "landuse::buildup:TSS",
                  {"landuse:Residential_1:buildup:TSS", "landuse:Residential_2:buildup:TSS"}));
    QVERIFY(check(ObjectRef::forSubcatch("S2"), "landuse::washoff_load:TSS",
                  {"landuse:Residential_1:washoff:TSS", "landuse:Residential_2:washoff:TSS",
                   "landuse::ponded_load:TSS"}));
}

void TestReportSeries::aTailReadContinuesTheSeries()
{
    const auto ref = ObjectRef::forSubcatch("S2");
    const auto d = find(mOut->resultDescriptorsFor(ref), "landuse:Residential_2:washoff:TSS");
    SeriesData whole, tail, end;
    mOut->getSeriesAt(ref, d, whole);
    tail.firstPeriod = 100;
    mOut->getSeriesAt(ref, d, tail);
    QVERIFY(tail.ok);
    QCOMPARE(tail.values, std::vector<double>(whole.values.begin() + 100, whole.values.end()));
    end.firstPeriod = mOut->periodCount();
    mOut->getSeriesAt(ref, d, end);
    QVERIFY(end.ok && end.values.empty());
}

void TestReportSeries::aRunWithoutSeriesListsNone()
{
    const auto off = open(QStringLiteral("/off"));
    QVERIFY(off);
    for (const auto &ref : {ObjectRef::forNode("J1"), ObjectRef::forSubcatch("S2")}) {
        QCOMPARE(seriesKeys(off->resultDescriptorsFor(ref)).size(), 0);
        for (const char *key :
             {"rdii::rdii_inflow", "rdii:UH1:rdii_flow", "landuse:Residential_1:washoff:TSS"}) {
            SeriesData s;
            off->getSeriesAt(
                ref, ResultDescriptor::forMeshVariable(QString::fromLatin1(key), {}, {}), s);
            QVERIFY(!s.ok && !s.errorMessage.isEmpty());
        }
    }
}

namespace
{
using openswmmvis::ui::AttributePickerMenu;
using openswmmvis::ui::ComparisonPlotDialog;
using openswmmvis::ui::PlotVariablePickerDialog;

QTreeWidgetItem *childNamed(const QTreeWidgetItem *parent, const QString &text)
{
    for (int i = 0; parent && i < parent->childCount(); ++i)
        if (parent->child(i)->text(0) == text)
            return parent->child(i);
    return nullptr;
}

QAction *actionNamed(const QMenu *menu, const QString &text)
{
    for (QAction *a : menu->actions())
        if (a->text() == text)
            return a;
    return nullptr;
}
} // namespace

void TestReportSeries::thePickerNestsTheParts()
{
    PlotVariablePickerDialog dlg({ObjectRef::forNode("J1"), ObjectRef::forSubcatch("S2")},
                                 mOut.get(), openswmmvis::plot::UnitSystem::US);
    auto *tree = dlg.findChild<QTreeWidget *>(QStringLiteral("variableTree"));
    QVERIFY(tree);
    QCOMPARE(tree->topLevelItemCount(), 3);
    auto *rdii = childNamed(tree->topLevelItem(1), QStringLiteral("RDII"));
    QVERIFY(rdii && !rdii->isExpanded());
    QVERIFY(childNamed(rdii, QStringLiteral("Total RDII inflow (ft³/s)")));
    auto *uh1 = childNamed(rdii, QStringLiteral("UH1"));
    QVERIFY(uh1);
    QCOMPARE(uh1->childCount(), 4);
    auto *lands = childNamed(tree->topLevelItem(2), QStringLiteral("Land uses"));
    auto *residential = childNamed(lands, QStringLiteral("Residential_1"));
    auto *washoff = childNamed(residential, QStringLiteral("TSS washoff (lbs/s)"));
    QVERIFY(washoff);

    // Ticking a group ticks what it holds, and every parent follows.
    uh1->setCheckState(0, Qt::Checked);
    washoff->setCheckState(0, Qt::Checked);
    QCOMPARE(tree->topLevelItem(1)->checkState(0), Qt::PartiallyChecked);
    const auto picked = dlg.checkedEntries();
    QCOMPARE(picked.size(), 5);
    QCOMPARE(picked.last().variableKey, QStringLiteral("landuse:Residential_1:washoff:TSS"));
    QCOMPARE(picked.last().ref.name, QStringLiteral("S2"));

    auto *filter = dlg.findChild<QLineEdit *>();
    filter->setText(QStringLiteral("washoff"));
    QVERIFY(!washoff->isHidden() && residential->isExpanded() && lands->isExpanded());
    QVERIFY(tree->topLevelItem(1)->isHidden());
    QVERIFY(childNamed(residential, QStringLiteral("TSS buildup (lbs)"))->isHidden());
    filter->clear();
    QVERIFY(!tree->topLevelItem(1)->isHidden());

    // A node without RDII keeps the total alone.
    PlotVariablePickerDialog plain({ObjectRef::forNode("J5")}, mOut.get(),
                                   openswmmvis::plot::UnitSystem::US);
    auto *none =
        childNamed(plain.findChild<QTreeWidget *>()->topLevelItem(1), QStringLiteral("RDII"));
    QVERIFY(none);
    QCOMPARE(none->childCount(), 1);
}

void TestReportSeries::theMenuHoldsThePartsInSubmenus()
{
    const auto ref = ObjectRef::forSubcatch("S2");
    std::unique_ptr<QMenu> menu(AttributePickerMenu::createForObjectKind(
        ObjectRef::Kind::Subcatch, openswmmvis::plot::UnitSystem::US));
    const qsizetype before = menu->actions().size();
    AttributePickerMenu::appendReportSeries(menu.get(), *mOut, ref);
    QVERIFY(menu->actions().size() > before);
    QVERIFY(!AttributePickerMenu::descriptorFrom(menu->actions().last()).isValid()); // still last

    QAction *lands = actionNamed(menu.get(), QStringLiteral("Land uses"));
    QVERIFY(lands && lands->menu());
    QAction *residential = actionNamed(lands->menu(), QStringLiteral("Residential_1"));
    QVERIFY(residential && residential->menu());
    QAction *washoff = actionNamed(residential->menu(), QStringLiteral("TSS washoff (lbs/s)"));
    QVERIFY(washoff);
    QCOMPARE(washoff->parent(), menu.get()); // how the map tools recognize a pick
    QCOMPARE(AttributePickerMenu::descriptorFrom(washoff).variableKey,
             QStringLiteral("landuse:Residential_1:washoff:TSS"));

    QAction *whole = actionNamed(residential->menu(), QStringLiteral("All of Residential_1"));
    QVERIFY(whole);
    const auto group = AttributePickerMenu::descriptorFrom(whole);
    QVERIFY(reportseries::isGroupKey(group.variableKey));
    const auto of = reportseries::choicesOf(*mOut, ref, group.variableKey);
    QCOMPARE(of.size(), 2);
    for (const auto &d : of)
        QVERIFY(d.variableKey.startsWith(QStringLiteral("landuse:Residential_1:")));
    // "All attributes" leaves the series out.
    const auto all = reportseries::choicesOf(*mOut, ref, QString());
    QVERIFY(!all.isEmpty());
    QCOMPARE(seriesKeys(all).size(), 0);

    // A run without the series gets no submenu.
    const auto off = open(QStringLiteral("/off"));
    std::unique_ptr<QMenu> plain(AttributePickerMenu::createForObjectKind(
        ObjectRef::Kind::Subcatch, openswmmvis::plot::UnitSystem::US));
    AttributePickerMenu::appendReportSeries(plain.get(), *off, ref);
    QCOMPARE(plain->actions().size(), before);
}

void TestReportSeries::partsStackOnOneChart()
{
    const auto s2 = ObjectRef::forSubcatch("S2");
    ComparisonPlotDialog dlg;
    dlg.resize(1000, 900);
    RunSource source;
    source.layer = open(QStringLiteral("/on"));
    source.label = QStringLiteral("Run");
    ComparisonPlotModel *model = dlg.model();
    const int run = model->addRunSource(source);
    const auto add = [&](const ObjectRef &ref, const char *key) {
        dlg.addSeries(run, ref, find(mOut->resultDescriptorsFor(ref), QString::fromLatin1(key)));
    };
    add(s2, "landuse::washoff_load:TSS"); // the total first: it must still end on top
    add(s2, "landuse:Residential_1:washoff:TSS");
    add(s2, "landuse:Residential_2:washoff:TSS");
    add(ObjectRef::forNode("J2"), "rdii:UH1:rdii_flow_short"); // one part alone does not stack
    QCOMPARE(model->rows().size(), 4);

    auto *stack = dlg.findChild<QAction *>(QStringLiteral("stackParts"));
    QVERIFY(stack && stack->isCheckable() && !stack->isChecked());
    stack->setChecked(true);
    QCOMPARE(model->rows().size(), 2);
    const AttributeRow row = model->rows().first();
    QVERIFY(row.stacked && !model->rows().last().stacked);
    QCOMPARE(row.seriesIndices, (QVector<int>{1, 2, 0}));
    QCOMPARE(row.descriptor().label(), QStringLiteral("TSS washoff"));

    const auto raw = model->resolveAllSeries();
    auto stacked = raw;
    model->stackSeries(stacked);
    double peak = 0.0, off = 0.0;
    for (std::size_t i = 0; i < raw[0].values.size(); ++i) {
        QCOMPARE(stacked[1].values[i], raw[1].values[i]);
        QCOMPARE(stacked[0].values[i], raw[0].values[i]);
        peak = std::max(peak, raw[0].values[i]);
        off = std::max(off, std::fabs(stacked[2].values[i] - raw[0].values[i]));
    }
    QVERIFY(peak > 0.0 && off <= 1e-5 * peak);

    dlg.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dlg));
    QTest::qWait(300);
    const auto areas = [&] {
        int n = 0;
        for (const auto *view : dlg.findChildren<QChartView *>())
            if (view->isVisible())
                for (const auto *s : view->chart()->series())
                    n += qobject_cast<const QAreaSeries *>(s) ? 1 : 0;
        return n;
    };
    QVERIFY(dlg.grab().save(kOutput + QStringLiteral("/stacked.png")));
    QCOMPARE(areas(), 2);

    // The statistics name each part.
    QStringList names;
    for (const auto *table : dlg.findChildren<QTableWidget *>())
        for (int r = 0; r < table->rowCount(); ++r)
            if (table->item(r, 0))
                names << table->item(r, 0)->text();
    QVERIFY(names.contains(QStringLiteral("Run — S2 (Residential_1: TSS washoff)")));
    QVERIFY(names.contains(QStringLiteral("Run — S2 (TSS washoff)")));

    // A hidden part leaves the stack.
    SeriesStyle hidden = model->spec(1).style;
    hidden.showLine = false;
    model->updateStyle(1, hidden);
    QTest::qWait(100);
    QCOMPARE(areas(), 1);
    stacked = raw;
    model->stackSeries(stacked);
    QCOMPARE(stacked[2].values, raw[2].values);

    stack->setChecked(false);
    QTest::qWait(100);
    QCOMPARE(model->rows().size(), 4);
    QCOMPARE(areas(), 0);
}

void TestReportSeries::theTableListsTheParts()
{
    SWMMResultsLayer layer(kOutput + QStringLiteral("/on/run.out"), nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(layer.openResults(warnings, errors), qPrintable(errors.join('\n')));
    openswmmvis::ui::TabularResultsDialog dlg(&layer);
    auto *kind = dlg.findChild<QComboBox *>(QStringLiteral("tabularKind"));
    auto *choice = dlg.findChild<QComboBox *>(QStringLiteral("tabularVariableOrObject"));
    auto *table = dlg.findChild<QTableView *>();
    QVERIFY(kind && choice && table);

    // By object, one row each: only the two nodes with UH1.
    kind->setCurrentIndex(kind->findData(int(openswmmvis::ui::TabularResultsDialog::Nodes)));
    choice->setCurrentIndex(choice->findText(QStringLiteral("RDII UH1: Total flow (ft³/s)")));
    QVERIFY(choice->currentIndex() >= 0);
    const auto *model = table->model();
    QCOMPARE(model->rowCount(), 2);
    QCOMPARE(model->index(0, 0).data().toString(), QStringLiteral("J1"));
    QCOMPARE(model->index(1, 0).data().toString(), QStringLiteral("J2"));
    QVERIFY(model->columnCount() > mOut->periodCount());

    // By variable: the subcatchment's own land uses.
    kind->setCurrentIndex(
        kind->findData(int(openswmmvis::ui::TabularResultsDialog::Subcatchments)));
    for (auto *radio : dlg.findChildren<QRadioButton *>())
        if (radio->text() == QLatin1String("By variable"))
            radio->setChecked(true);
    const auto headers = [&] {
        QStringList out;
        for (int c = 0; c < model->columnCount(); ++c)
            out << model->headerData(c, Qt::Horizontal).toString();
        return out.join('|');
    };
    choice->setCurrentIndex(choice->findText(QStringLiteral("S2")));
    QVERIFY2(headers().contains("Residential_1: TSS washoff"), qPrintable(headers()));
    choice->setCurrentIndex(choice->findText(QStringLiteral("S7")));
    QVERIFY2(!headers().contains("Residential_1"), qPrintable(headers()));
}

void TestReportSeries::theDashboardTotalsTheParts()
{
    SWMMResultsLayer layer(kOutput + QStringLiteral("/on/run.out"), nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(layer.openResults(warnings, errors), qPrintable(errors.join('\n')));
    openswmmvis::ui::StatisticsDashboardDialog dlg(&layer);
    const auto value = [&](const char *name, const QString &object, const QString &part,
                           const QString &header) {
        auto *view = dlg.findChild<QTableView *>(QString::fromLatin1(name));
        const auto *m = view ? view->model() : nullptr;
        for (int c = 0; m && c < m->columnCount(); ++c)
            for (int r = 0; r < m->rowCount(); ++r)
                if (m->headerData(c, Qt::Horizontal).toString() == header &&
                    m->index(r, 0).data().toString() == object &&
                    m->index(r, 1).data().toString() == part)
                    return m->index(r, c).data(Qt::EditRole).toDouble();
        return std::nan("");
    };
    const auto near = [](double a, double b) { return a > 0 && std::fabs(a - b) <= 1e-5 * a; };
    const auto rdii = [&](const char *h) {
        return value("seriesTableRdii", "J1", "UH1", QString::fromUtf8(h));
    };
    QVERIFY(near(rdii("Total flow, volume (ft³)"), rdii("Short response, volume (ft³)") +
                                                       rdii("Medium response, volume (ft³)") +
                                                       rdii("Long response, volume (ft³)")));
    QVERIFY(rdii("Peak flow (ft³/s)") > 0);

    // The land uses' washoff and the ponded load add up to the subcatchment's washoff.
    const auto ref = ObjectRef::forSubcatch("S2");
    const auto integral = [&](const char *key) {
        SeriesData s;
        mOut->getSeriesAt(ref, find(mOut->resultDescriptorsFor(ref), QString::fromLatin1(key)), s);
        double sum = 0;
        for (double v : s.values)
            sum += v * mOut->reportStepSeconds();
        return sum;
    };
    const QString total = QStringLiteral("TSS washoff, total (lbs)");
    const double lands = value("seriesTableLandUses", "S2", "Residential_1", total) +
                         value("seriesTableLandUses", "S2", "Residential_2", total);
    QVERIFY(
        near(integral("landuse::washoff_load:TSS"), lands + integral("landuse::ponded_load:TSS")));
    dlg.show();
    for (auto *tabs : dlg.findChildren<QTabWidget *>())
        for (int i = 0; i < tabs->count(); ++i)
            if (tabs->tabText(i) == QLatin1String("Land uses"))
                tabs->setCurrentIndex(i);
    QVERIFY(QTest::qWaitForWindowExposed(&dlg));
    QVERIFY(dlg.grab().save(kOutput + QStringLiteral("/dashboard_land_uses.png")));

    // A run that kept no series has no such tabs.
    SWMMResultsLayer off(kOutput + QStringLiteral("/off/run.out"), nullptr);
    QVERIFY(off.openResults(warnings, errors));
    dlg.setResultsLayer(&off);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(!dlg.findChild<QTableView *>(QStringLiteral("seriesTableRdii")));
    QVERIFY(!dlg.findChild<QTableView *>(QStringLiteral("seriesTableLandUses")));
}

void TestReportSeries::pluginsReadTheParts()
{
    QString error;
    const auto cursor =
        openswmmvis::openResultsCursor(kOutput + QStringLiteral("/on/run.out"), &error);
    QVERIFY2(cursor, qPrintable(error));
    const QString key = sdkVariableKey(
        ResultDescriptor::forMeshVariable(QStringLiteral("rdii:UH2:rdii_flow"), {}, {}));
    QStringList keys;
    for (const auto &v : cursor->variables(QStringLiteral("node")))
        keys << v.variableKey;
    QCOMPARE(keys.count(key), 1);
    QVector<double> series, frame;
    QVERIFY2(cursor->series("node", "J1", key, 0, -1, &series, &error), qPrintable(error));
    const auto peak = std::max_element(series.begin(), series.end());
    QVERIFY(*peak > 0);
    QVERIFY2(cursor->frame("node", key, peak - series.begin(), &frame, &error), qPrintable(error));
    const auto names = cursor->objects(QStringLiteral("node"));
    QCOMPARE(frame.size(), names.size());
    for (int i = 0; i < names.size(); ++i)
        QVERIFY(names[i] == "J1" ? frame[i] == *peak : std::isnan(frame[i]));
    QVERIFY(cursor->series("node", "J2", key, 0, -1, &series, &error)); // J2 has UH1 only
    QVERIFY(!series.isEmpty());
    for (const double v : series)
        QVERIFY(std::isnan(v));
}

void TestReportSeries::theOtherFamiliesHaveTheirGroups()
{
    scenario_fixture::Builder b(kOutput + QStringLiteral("/others"),
                                QStringLiteral(REPORT_SERIES_MODEL));
    QVERIFY2(b.save(otherEdits()), qPrintable(b.error()));
    QVERIFY2(!b.commit(QStringLiteral("Imported")).isEmpty(), qPrintable(b.error()));
    QVERIFY2(b.run(true), qPrintable(b.error()));
    const auto state = openswmmvis::history::engine::readState(b.project());
    QCOMPARE(state.runs.size(), 1);
    const GpkgRunLayer gpkg(b.project(), state.runs[0].id, QStringLiteral("Run"));
    const auto out = open(QStringLiteral("/others"));
    QVERIFY(out);

    // Each object lists what it holds, and both files give the same values.
    const std::pair<ObjectRef, int> expected[] = {
        {ObjectRef::forNode("J1"), 7 + 2},          {ObjectRef::forNode("J5"), 2},
        {ObjectRef::forLink("C1"), 4 + 4},          {ObjectRef::forLink("C2"), 4},
        {ObjectRef::forSubcatch("S1"), 2 + 2 * 12}, {ObjectRef::forSubcatch("S2"), 2},
        {ObjectRef::forSubcatch("S3"), 0}};
    for (const auto &[ref, count] : expected) {
        const auto own = out->resultDescriptorsFor(ref);
        const auto keys = seriesKeys(own);
        // Land use series are off here, so every key is one of the other families.
        QVERIFY2(keys.size() == count, qPrintable(ref.name + ": " + keys.join(' ')));
        QCOMPARE(seriesKeys(gpkg.resultDescriptorsFor(ref)), keys);
        for (const QString &key : keys) {
            SeriesData a, c;
            out->getSeriesAt(ref, find(own, key), a);
            gpkg.getSeriesAt(ref, find(own, key), c);
            QVERIFY2(a.ok && c.ok, qPrintable(key + a.errorMessage + c.errorMessage));
            QCOMPARE(c.values.size(), a.values.size());
            for (std::size_t i = 0; i < a.values.size(); ++i)
                QVERIFY(std::fabs(a.values[i] - c.values[i]) <=
                        1e-6 * std::max(1.0, std::fabs(a.values[i])));
            QCOMPARE(find(gpkg.resultDescriptorsFor(ref), key).variableUnits,
                     find(own, key).variableUnits);
        }
    }
    QCOMPARE(find(out->resultDescriptorsFor(ObjectRef::forLink("C2")), "series:regime::froude")
                 .variableUnits,
             QString());

    // The picker: one group for each family, and one inside it for each LID unit and inlet.
    PlotVariablePickerDialog dlg(
        {ObjectRef::forNode("J1"), ObjectRef::forLink("C1"), ObjectRef::forSubcatch("S1")},
        out.get(), openswmmvis::plot::UnitSystem::US);
    auto *tree = dlg.findChild<QTreeWidget *>(QStringLiteral("variableTree"));
    QCOMPARE(childNamed(tree->topLevelItem(1), QStringLiteral("Inflow parts"))->childCount(), 7);
    QVERIFY(childNamed(childNamed(tree->topLevelItem(2), QStringLiteral("Flow regime")),
                       QStringLiteral("Froude number")));
    QCOMPARE(childNamed(childNamed(tree->topLevelItem(2), QStringLiteral("Inlets")),
                        QStringLiteral("Grate1"))
                 ->childCount(),
             4);
    auto *units = childNamed(tree->topLevelItem(3), QStringLiteral("LID units"));
    QCOMPARE(units->childCount(), 2);
    QVERIFY(childNamed(childNamed(units, QStringLiteral("RG#2")),
                       QStringLiteral("Storage depth (in)")));
    QCOMPARE(childNamed(units, QStringLiteral("RG#2"))->childCount(), 12);
    for (const char *rate : {"Total inflow (in/hr)", "Surface infiltration (in/hr)",
                             "Pavement percolation (in/hr)", "Soil percolation (in/hr)"})
        QVERIFY2(childNamed(childNamed(units, QStringLiteral("RG#1")), QString::fromLatin1(rate)),
                 rate);
    dlg.resize(520, 760);
    tree->expandAll();
    dlg.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dlg));
    QVERIFY(dlg.grab().save(kOutput + QStringLiteral("/picker_other_families.png")));

    // The map menu: a submenu for each family, with everything in it as one choice.
    std::unique_ptr<QMenu> menu(AttributePickerMenu::createForObjectKind(
        ObjectRef::Kind::Node, openswmmvis::plot::UnitSystem::US));
    AttributePickerMenu::appendReportSeries(menu.get(), *out, ObjectRef::forNode("J1"));
    QVERIFY(actionNamed(menu.get(), QStringLiteral("Outflow and losses")));
    QAction *parts = actionNamed(menu.get(), QStringLiteral("Inflow parts"));
    QVERIFY(parts && parts->menu());
    const auto all = AttributePickerMenu::descriptorFrom(
        actionNamed(parts->menu(), QStringLiteral("All of Inflow parts")));
    QVERIFY(reportseries::isGroupKey(all.variableKey));
    QCOMPARE(reportseries::choicesOf(*out, ObjectRef::forNode("J1"), all.variableKey).size(), 7);

    // The inflow parts of a node stack as one total, with its RDII inflow.
    const QString total = reportseries::wholeOf(QStringLiteral("series:inflows::inflow_runoff"));
    QVERIFY(!total.isEmpty());
    QCOMPARE(reportseries::wholeOf(QStringLiteral("rdii::rdii_inflow")), total);
    QCOMPARE(reportseries::wholeOf(QStringLiteral("series:regime::froude")), QString());
}

QTEST_MAIN(TestReportSeries)
#include "test_reportseries.moc"
