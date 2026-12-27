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

#include "plot/gpkgrunlayer.h"
#include "plot/reportseries.h"
#include "plot/swmmoutrunlayer.h"
#include "scenario_fixture.h"
#include "ui/dialogs/comparisonplotdialog.h"
#include "ui/dialogs/plotvariablepickerdialog.h"
#include "ui/widgets/attributepickermenu.h"

#include <QAction>
#include <QAreaSeries>
#include <QChartView>
#include <QLineEdit>
#include <QMenu>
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
                                        {"COVERAGE", "Low: density", "washoff:Fe:II"}};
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
    for (const char *other : {"pollutant_load:TSS", "groundwater:head", "rdii:UH1:depth", ""})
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
                                 mOut.get(), UnitSystem::US);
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
    PlotVariablePickerDialog plain({ObjectRef::forNode("J5")}, mOut.get(), UnitSystem::US);
    auto *none =
        childNamed(plain.findChild<QTreeWidget *>()->topLevelItem(1), QStringLiteral("RDII"));
    QVERIFY(none);
    QCOMPARE(none->childCount(), 1);
}

void TestReportSeries::theMenuHoldsThePartsInSubmenus()
{
    const auto ref = ObjectRef::forSubcatch("S2");
    std::unique_ptr<QMenu> menu(
        AttributePickerMenu::createForObjectKind(ObjectRef::Kind::Subcatch, UnitSystem::US));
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
    std::unique_ptr<QMenu> plain(
        AttributePickerMenu::createForObjectKind(ObjectRef::Kind::Subcatch, UnitSystem::US));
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

QTEST_MAIN(TestReportSeries)
#include "test_reportseries.moc"
