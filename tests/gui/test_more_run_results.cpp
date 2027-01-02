/**
 * @file      test_more_run_results.cpp
 * @brief     Scenario Manager > More results to keep...: the groups a model has, their sizes, and
 *            the dialog. Captures go to tests/output/scenario_dialogs.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include <QCheckBox>
#include <QDir>
#include <QLabel>
#include <QPushButton>
#include <QTest>

#include <openswmm/engine/openswmm_controls.h>
#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_infrastructure.h>
#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_model.h>

#include "dialog_a11y_checks.h"
#include "simulation/runresultgroups.h"
#include "ui/dialogs/morerunresultsdialog.h"
#include "ui/theme/thememanager.h"

using namespace openswmmvis;
using openswmmvis::simulation::RunResultGroup;
using openswmmvis::ui::MoreRunResultsDialog;

namespace
{
const QString kDialogs = QStringLiteral(SCENARIO_DIALOG_OUTPUT);

RunResultGroup groupOf(SWMM_Engine e, const char *family)
{
    for (const auto &g : simulation::runResultGroups(e))
        if (g.family == QLatin1String(family))
            return g;
    return {};
}
} // namespace

class TestMoreRunResults : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();
    void theModelsObjectsAreCounted();
    void onlyReportedObjectsCount();
    void aRuledConduitIsControlled();
    void aLidUnitHasTwelveValues();
    void theDialogAddsUpTheSizes();
    void accessibilityAndCapture();

private:
    SWMM_Engine mEngine = nullptr;
};

void TestMoreRunResults::initTestCase()
{
    QVERIFY(QDir().mkpath(kDialogs));
    mEngine = swmm_engine_create();
    const QByteArray base = (kDialogs + QStringLiteral("/more_results")).toUtf8();
    QCOMPARE(swmm_engine_open(mEngine, SCENARIO_TEST_MODEL, (base + ".rpt").constData(),
                              (base + ".out").constData(), nullptr),
             SWMM_OK);
}

void TestMoreRunResults::cleanupTestCase()
{
    swmm_engine_close(mEngine);
    swmm_engine_destroy(mEngine);
}

void TestMoreRunResults::theModelsObjectsAreCounted()
{
    const auto groups = simulation::runResultGroups(mEngine);
    QCOMPARE(groups.size(), 9);
    const int nodes = swmm_node_count(mEngine);
    QCOMPARE(groupOf(mEngine, "INFLOWS").values, qint64(nodes) * 7);
    QCOMPARE(groupOf(mEngine, "INFLOWS").objects, QStringLiteral("%1 nodes").arg(nodes));
    QCOMPARE(groupOf(mEngine, "SURFACE").values, qint64(swmm_subcatch_count(mEngine)) * 2);
    QCOMPARE(groupOf(mEngine, "INLETS").values, qint64(0));
    QCOMPARE(groupOf(mEngine, "INLETS").objects, QStringLiteral("None in this model"));
    // Every family is one the engine knows.
    for (const auto &g : groups)
        QCOMPARE(swmm_engine_set_run_series(mEngine, g.family.toUtf8().constData()), SWMM_OK);
    QVERIFY(simulation::runReportSteps(mEngine) > 0);
    QVERIFY(simulation::runResultGroups(nullptr).isEmpty());
}

void TestMoreRunResults::onlyReportedObjectsCount()
{
    QCOMPARE(swmm_options_set(mEngine, "RPT_NODES", "J1,J2"), SWMM_OK);
    QCOMPARE(groupOf(mEngine, "INFLOWS").objects, QStringLiteral("2 nodes"));
    QCOMPARE(swmm_options_set(mEngine, "RPT_NODES", "NONE"), SWMM_OK);
    QCOMPARE(groupOf(mEngine, "INFLOWS").values, qint64(0));
    QCOMPARE(groupOf(mEngine, "INFLOWS").objects, QStringLiteral("None reported"));
    QCOMPARE(swmm_options_set(mEngine, "RPT_NODES", "ALL"), SWMM_OK);
}

void TestMoreRunResults::aRuledConduitIsControlled()
{
    const qint64 before = groupOf(mEngine, "SETTINGS").values;
    QCOMPARE(swmm_control_add_rule(mEngine, "RULE R1\nIF NODE J1 DEPTH > 1\n"
                                            "AND CONDUIT C2 FLOW > 0\n"
                                            "THEN CONDUIT C1 STATUS = CLOSED\n"
                                            "ELSE CONDUIT C1 STATUS = OPEN\n"),
             SWMM_OK);
    QCOMPARE(groupOf(mEngine, "SETTINGS").values, before + 2); // C1, not C2
}

void TestMoreRunResults::aLidUnitHasTwelveValues()
{
    const qint64 before = groupOf(mEngine, "LID").values;
    QCOMPARE(swmm_lid_add(mEngine, "RG", 1), SWMM_OK);
    QCOMPARE(swmm_lid_usage_add(mEngine, 0, swmm_lid_index(mEngine, "RG"), 1, 100, 10, 0, 0),
             SWMM_OK);
    QCOMPARE(groupOf(mEngine, "LID").values, before + 12);
}

void TestMoreRunResults::theDialogAddsUpTheSizes()
{
    const QVector<RunResultGroup> groups{
        {QStringLiteral("INFLOWS"), QStringLiteral("Inflow parts"), QStringLiteral("10 nodes"), 70},
        {QStringLiteral("LID"), QStringLiteral("LID units"), QStringLiteral("2 units"), 16},
        {QStringLiteral("INLETS"), QStringLiteral("Street inlets"),
         QStringLiteral("None in this model"), 0}};
    MoreRunResultsDialog dialog(groups, 1000, {QStringLiteral("INLETS")});
    const auto box = [&dialog](const char *family) {
        return dialog.findChild<QCheckBox *>(QStringLiteral("moreRunResults_") +
                                             QLatin1String(family));
    };
    auto *total = dialog.findChild<QLabel *>(QStringLiteral("moreRunResultsTotal"));
    QVERIFY(total);
    QCOMPARE(total->text(), QStringLiteral("Adds nothing to a run"));
    QVERIFY(!box("INFLOWS")->isChecked() && !box("INLETS")->isEnabled());
    box("INFLOWS")->click();
    QCOMPARE(total->text(), QStringLiteral("Adds about 280 kB to each run"));
    box("LID")->click();
    QCOMPARE(total->text(), QStringLiteral("Adds about 344 kB to each run"));
    // Chosen while the model had inlets: kept for when it has them again.
    QCOMPARE(dialog.chosen(), (QStringList{QStringLiteral("INFLOWS"), QStringLiteral("LID"),
                                           QStringLiteral("INLETS")}));
}

void TestMoreRunResults::accessibilityAndCapture()
{
    using openswmmvis::ui::ThemeManager;
    for (const auto mode : {ThemeManager::Mode::Light, ThemeManager::Mode::Dark}) {
        ThemeManager::instance()->setMode(mode);
        MoreRunResultsDialog dialog(simulation::runResultGroups(mEngine),
                                    simulation::runReportSteps(mEngine),
                                    {QStringLiteral("INFLOWS"), QStringLiteral("REGIME")});
        swmmvis_test::assertDialogA11y(&dialog);
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        QVERIFY(dialog.grab().save(kDialogs + (mode == ThemeManager::Mode::Light
                                                   ? QStringLiteral("/more-results.png")
                                                   : QStringLiteral("/more-results-dark.png"))));
    }
    ThemeManager::instance()->setMode(ThemeManager::Mode::Light);
}

QTEST_MAIN(TestMoreRunResults)
#include "test_more_run_results.moc"
