/**
 * @file      test_wateragesourcesdialog.cpp
 * @brief     Y3 — the Water Age Sources editor, driven through its widgets.
 *
 * @details This is the first GUI round of the subplan whose *wiring* has an
 *          automated observer: the dialog is dependency-light (Qt Widgets +
 *          `openswmm_water_age.h`), so a test can construct it, hydrate it
 *          from an engine, click OK, and read the engine back — the
 *          `ClimatologyDialog` precedent. Y1's page could not be tested
 *          this way (`tests/gui/CMakeLists.txt:1996`), which is exactly why
 *          this dialog was kept free of project/layer dependencies.
 *
 *          The claims:
 *          1. Hydration — global ages and per-node overrides land in the
 *             widgets, negatives included (engine D-NS1 makes them legal).
 *          2. Write-back — an edited value reaches the engine on OK.
 *          3. A no-op OK writes NOTHING (the churn discipline; a dialog
 *             that rewrites every key on every OK dirties projects and
 *             defeats change tracking).
 *          4. Overrides add / update / remove, and a row deleted in the
 *             table is removed from the engine rather than surviving as a
 *             stale key.
 *          5. The editor cannot author what the parser refuses — only
 *             DWF and EXTERNAL_INFLOW appear as override sources.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/dialogs/wateragesourcesdialog.h"

#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_model.h>
#include <openswmm/engine/openswmm_nodes.h>
#include <openswmm/engine/openswmm_process_components.h>
#include <openswmm/engine/openswmm_water_age.h>

#include <QAccessible>
#include <QComboBox>
#include <QDir>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QObject>
#include <QPushButton>
#include <QSignalSpy>
#include <QTableWidget>
#include <QTest>
#include <QStringList>

using OpenSWMMVis::WaterAgeSourcesDialog;

namespace
{

/*! A BUILDING-state engine with two nodes, so override rows have targets. */
/** @brief Allocate an editable BUILDING engine with junctions J0 and J1 for override targets.
 * @return Newly owned engine, which the caller destroys. Allocation is checked only by Q_ASSERT and node-add results are not checked. */
SWMM_Engine makeAgeEngine()
{
    SWMM_Engine e = swmm_engine_new();
    Q_ASSERT(e != nullptr);
    swmm_node_add(e, "J0", 0 /*JUNCTION*/);
    swmm_node_add(e, "J1", 0 /*JUNCTION*/);
    return e;
}

/** @brief Borrow a global source-age editor by source identifier.
 * @param[in] dlg Dialog owning the child widget.
 * @param[in] source Engine water-age source enum value used in its object name.
 * @return Borrowed spin box, or nullptr when no matching child exists; callers requiring it must check before dereferencing. */
QDoubleSpinBox *globalSpin(WaterAgeSourcesDialog &dlg, int source)
{
    return dlg.findChild<QDoubleSpinBox *>(QStringLiteral("wa_globalSpin_%1").arg(source));
}

/** @brief Drive the real dialog acceptance button synchronously.
 * @param[in,out] dlg Dialog whose button box is required by a QtTest assertion; its OK button is assumed to exist. A missing box records failure and returns from this helper; acceptance may write the borrowed engine. */
void clickOk(WaterAgeSourcesDialog &dlg)
{
    auto *bb = dlg.findChild<QDialogButtonBox *>();
    QVERIFY(bb);
    bb->button(QDialogButtonBox::Ok)->click();
}

/** @brief Capture global source ages and ordered overrides for rollback comparisons.
 * @param[in] engine Required live engine readable through the water-age API.
 * @return Strings recording seven global source ages and all reported overrides in hours, getter codes and seventeen-digit values. Override-count errors are not separately recorded; this helper does not mutate the engine. */
QStringList engineAgeState(SWMM_Engine engine)
{
    QStringList state;
    for (int source :
         {SWMM_AGE_SRC_RAINFALL, SWMM_AGE_SRC_DWF, SWMM_AGE_SRC_GW, SWMM_AGE_SRC_RDII,
          SWMM_AGE_SRC_EXTERNAL_INFLOW, SWMM_AGE_SRC_IFACE, SWMM_AGE_SRC_INITIAL_STATE}) {
        double hours = 0.0;
        const int rc = swmm_water_age_get_global_source(engine, source, &hours);
        state.append(QStringLiteral("global:%1:%2:%3").arg(source).arg(rc).arg(hours, 0, 'g', 17));
    }
    int count = 0;
    swmm_water_age_override_count(engine, &count);
    for (int i = 0; i < count; ++i) {
        int source = -1, node = -1;
        double hours = 0.0;
        const int rc = swmm_water_age_get_override(engine, i, &source, &node, &hours);
        state.append(QStringLiteral("override:%1:%2:%3:%4")
                         .arg(source)
                         .arg(node)
                         .arg(rc)
                         .arg(hours, 0, 'g', 17));
    }
    return state;
}

} // namespace

class TestWaterAgeSourcesDialog : public QObject
{
    Q_OBJECT
private slots:
    void invalidationDiscardsDraftAndGuardsLaterSignals();
    void constructsWithNullEngine();
    void hydratesGlobalsIncludingNegatives();
    void writesEditedGlobalOnOk();
    void acceptedAgesSurviveSaveAndReopen();
    void refusedRegistrationPutsBackEveryAge();
    void noOpOkWritesNothing();
    void overridesAddUpdateAndRemove();
    void overrideSourcesAreParserScoped();
    void duplicateOverrideRefusesAllWritesAndAllowsCorrection();
    void missingSelectionRefusesAllWritesAndAllowsCorrection_data();
    void missingSelectionRefusesAllWritesAndAllowsCorrection();
    void invalidDraftDismissal_data();
    void invalidDraftDismissal();
    void tableControlsExposeAccessibleIdentityAfterRemoval();
    void rowActionsCannotBecomeEnterDefault();
    void exactValuesSurviveRoundedDisplay_data();
    void exactValuesSurviveRoundedDisplay();
};

/** @brief Verify a null-engine water-age dialog constructs without reporting writes. */
void TestWaterAgeSourcesDialog::constructsWithNullEngine()
{
    // Must not crash with no engine — every read path early-returns.
    WaterAgeSourcesDialog dlg(nullptr, nullptr);
    QCOMPARE(dlg.wroteAnyChanges(), false);
}

/** @brief Verify global ages hydrate in hours, including a negative RDII extraction age, without marking changes. */
void TestWaterAgeSourcesDialog::hydratesGlobalsIncludingNegatives()
{
    SWMM_Engine e = makeAgeEngine();
    QCOMPARE(swmm_water_age_set_global_source(e, SWMM_AGE_SRC_INITIAL_STATE, 1.5), SWMM_OK);
    // D-NS1: a negative source age is EXTRACTION, and must survive into the
    // editor rather than being validated away or clamped to zero.
    QCOMPARE(swmm_water_age_set_global_source(e, SWMM_AGE_SRC_RDII, -2.0), SWMM_OK);

    WaterAgeSourcesDialog dlg(e, nullptr);
    auto *init = globalSpin(dlg, SWMM_AGE_SRC_INITIAL_STATE);
    auto *rdii = globalSpin(dlg, SWMM_AGE_SRC_RDII);
    QVERIFY(init && rdii);
    QCOMPARE(init->value(), 1.5);
    QCOMPARE(rdii->value(), -2.0);
    QCOMPARE(dlg.wroteAnyChanges(), false);

    swmm_engine_destroy(e);
}

/** @brief Verify changing the groundwater global age to six hours reaches the engine on OK. */
void TestWaterAgeSourcesDialog::writesEditedGlobalOnOk()
{
    SWMM_Engine e = makeAgeEngine();
    WaterAgeSourcesDialog dlg(e, nullptr);

    auto *gw = globalSpin(dlg, SWMM_AGE_SRC_GW);
    QVERIFY(gw);
    gw->setValue(6.0);
    clickOk(dlg);

    QVERIFY(dlg.wroteAnyChanges());
    double h = 0.0;
    QCOMPARE(swmm_water_age_get_global_source(e, SWMM_AGE_SRC_GW, &h), SWMM_OK);
    QCOMPARE(h, 6.0);

    swmm_engine_destroy(e);
}

/**
 * @brief Require accepted ages to survive a save: the accept registers the water-age component
 * (absent from the deck), the native writer publishes its file, and a reopened model reads the age.
 * Without the registration the writer saved no [WATER_AGE_SOURCES] and the age reopened as 0 h.
 * Files are retained under SWMMVIS_GUI_TEST_DATA/output_wateragesources.
 */
void TestWaterAgeSourcesDialog::acceptedAgesSurviveSaveAndReopen()
{
    const auto input = QFINDTESTDATA("data/mini_2d.inp");
    QVERIFY(!input.isEmpty());
    QDir out(QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")))
                 .filePath(QStringLiteral("output_wateragesources")));
    QVERIFY(out.removeRecursively() || !out.exists());
    QVERIFY(QDir().mkpath(out.path()));
    SWMM_Engine e = swmm_engine_create();
    QVERIFY(e);
    QCOMPARE(swmm_engine_open(e, input.toUtf8().constData(),
                              out.filePath("before.rpt").toUtf8().constData(),
                              out.filePath("before.out").toUtf8().constData(), nullptr),
             SWMM_OK);
    QVERIFY(swmm_process_component_find(e, "org.hydrocouple.openswmm.waterage") < 0);
    {
        WaterAgeSourcesDialog dlg(e, nullptr);
        auto *gw = globalSpin(dlg, SWMM_AGE_SRC_GW);
        QVERIFY(gw);
        gw->setValue(6.0);
        clickOk(dlg);
        QVERIFY(dlg.wroteAnyChanges());
    }
    const int component = swmm_process_component_find(e, "org.hydrocouple.openswmm.waterage");
    QVERIFY(component >= 0);
    const auto saved = out.filePath("saved.inp").toUtf8();
    QCOMPARE(swmm_model_write(e, saved.constData()), SWMM_OK);
    QCOMPARE(out.entryList({QStringLiteral("water-age-*.age")}, QDir::Files).size(), 1);
    swmm_engine_destroy(e);

    SWMM_Engine reopened = swmm_engine_create();
    QVERIFY(reopened);
    QCOMPARE(swmm_engine_open(reopened, saved.constData(),
                              out.filePath("reopened.rpt").toUtf8().constData(),
                              out.filePath("reopened.out").toUtf8().constData(), nullptr),
             SWMM_OK);
    double h = 0.0;
    QCOMPARE(swmm_water_age_get_global_source(reopened, SWMM_AGE_SRC_GW, &h), SWMM_OK);
    QCOMPARE(h, 6.0);
    swmm_engine_destroy(reopened);
}

/**
 * @brief Require OK to be all or nothing: an initialized engine takes water-age writes but refuses
 * the component registration (lifecycle), so the edited global and the removed override come back,
 * nothing is emitted and the dialog stays open saying no changes were applied.
 * Files are retained under SWMMVIS_GUI_TEST_DATA/output_wateragesources_rollback.
 */
void TestWaterAgeSourcesDialog::refusedRegistrationPutsBackEveryAge()
{
    const auto input = QFINDTESTDATA("data/mini_2d.inp");
    QVERIFY(!input.isEmpty());
    QDir out(QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")))
                 .filePath(QStringLiteral("output_wateragesources_rollback")));
    QVERIFY(out.removeRecursively() || !out.exists());
    QVERIFY(QDir().mkpath(out.path()));
    SWMM_Engine e = swmm_engine_create();
    QVERIFY(e);
    QCOMPARE(swmm_engine_open(e, input.toUtf8().constData(),
                              out.filePath("rollback.rpt").toUtf8().constData(),
                              out.filePath("rollback.out").toUtf8().constData(), nullptr),
             SWMM_OK);
    QCOMPARE(swmm_water_age_set_global_source(e, SWMM_AGE_SRC_GW, 2.5), SWMM_OK);
    QCOMPARE(swmm_water_age_set_override(e, SWMM_AGE_SRC_DWF, 0, 4.0), SWMM_OK);
    QCOMPARE(swmm_engine_initialize(e), SWMM_OK);
    QVERIFY(swmm_process_component_find(e, "org.hydrocouple.openswmm.waterage") < 0);
    const QStringList before = engineAgeState(e);
    {
        WaterAgeSourcesDialog dlg(e, nullptr);
        QSignalSpy applied(&dlg, &WaterAgeSourcesDialog::changesApplied);
        QSignalSpy accepted(&dlg, &QDialog::accepted);
        auto *gw = globalSpin(dlg, SWMM_AGE_SRC_GW);
        QVERIFY(gw);
        gw->setValue(6.0);
        auto *tbl = dlg.findChild<QTableWidget *>(QStringLiteral("wa_overrideTable"));
        QVERIFY(tbl);
        QCOMPARE(tbl->rowCount(), 1);
        tbl->setCurrentCell(0, 0);
        dlg.findChild<QPushButton *>(QStringLiteral("wa_removeBtn"))->click();
        clickOk(dlg);
        QCOMPARE(engineAgeState(e), before);
        QCOMPARE(dlg.lastWriteCount(), 0);
        QVERIFY(!dlg.wroteAnyChanges());
        QCOMPARE(applied.count(), 0);
        QCOMPARE(accepted.count(), 0);
        auto *error = dlg.findChild<QLabel *>(QStringLiteral("wa_validationError"));
        QVERIFY(error);
        QVERIFY2(error->text().contains(QStringLiteral("No changes were applied")),
                 qPrintable(error->text()));
    }
    QVERIFY(swmm_process_component_find(e, "org.hydrocouple.openswmm.waterage") < 0);
    swmm_engine_destroy(e);
}

/** @brief Verify accepting an untouched editor performs zero writes and preserves the existing DWF source age. */
void TestWaterAgeSourcesDialog::noOpOkWritesNothing()
{
    SWMM_Engine e = makeAgeEngine();
    QCOMPARE(swmm_water_age_set_global_source(e, SWMM_AGE_SRC_DWF, 3.0), SWMM_OK);

    WaterAgeSourcesDialog dlg(e, nullptr);
    clickOk(dlg); // opened and accepted without touching anything

    QCOMPARE(dlg.lastWriteCount(), 0);
    QCOMPARE(dlg.wroteAnyChanges(), false);
    // ...and the pre-existing value is untouched.
    double h = 0.0;
    QCOMPARE(swmm_water_age_get_global_source(e, SWMM_AGE_SRC_DWF, &h), SWMM_OK);
    QCOMPARE(h, 3.0);

    swmm_engine_destroy(e);
}

/** @brief Verify an existing override hydrates, updates in place and is removed from the engine after deleting its table row.
 * The implemented case edits/deletes a pre-existing row; it does not create a new override through Add. */
void TestWaterAgeSourcesDialog::overridesAddUpdateAndRemove()
{
    SWMM_Engine e = makeAgeEngine();
    // One override already in the engine: DWF at node 0.
    QCOMPARE(swmm_water_age_set_override(e, SWMM_AGE_SRC_DWF, 0, 4.0), SWMM_OK);

    {
        WaterAgeSourcesDialog dlg(e, nullptr);
        auto *tbl = dlg.findChild<QTableWidget *>(QStringLiteral("wa_overrideTable"));
        QVERIFY(tbl);
        QCOMPARE(tbl->rowCount(), 1); // hydrated
        auto *hours = qobject_cast<QDoubleSpinBox *>(tbl->cellWidget(0, 2));
        QVERIFY(hours);
        QCOMPARE(hours->value(), 4.0);

        hours->setValue(7.5); // update in place
        clickOk(dlg);
        QVERIFY(dlg.wroteAnyChanges());
    }
    int count = 0;
    QCOMPARE(swmm_water_age_override_count(e, &count), SWMM_OK);
    QCOMPARE(count, 1); // updated, not appended
    int src = 0, node = 0;
    double h = 0.0;
    QCOMPARE(swmm_water_age_get_override(e, 0, &src, &node, &h), SWMM_OK);
    QCOMPARE(h, 7.5);

    // Now delete the row and confirm the engine drops the key — a stale
    // key here would keep applying an age the user removed.
    {
        WaterAgeSourcesDialog dlg(e, nullptr);
        auto *tbl = dlg.findChild<QTableWidget *>(QStringLiteral("wa_overrideTable"));
        QVERIFY(tbl);
        QCOMPARE(tbl->rowCount(), 1);
        tbl->setCurrentCell(0, 0);
        auto *rem = dlg.findChild<QPushButton *>(QStringLiteral("wa_removeBtn"));
        QVERIFY(rem);
        rem->click();
        QCOMPARE(tbl->rowCount(), 0);
        clickOk(dlg);
        QVERIFY(dlg.wroteAnyChanges());
    }
    QCOMPARE(swmm_water_age_override_count(e, &count), SWMM_OK);
    QCOMPARE(count, 0);

    swmm_engine_destroy(e);
}

/** @brief Verify Add offers only DWF/external-inflow override sources and populates node choices from the engine. */
void TestWaterAgeSourcesDialog::overrideSourcesAreParserScoped()
{
    SWMM_Engine e = makeAgeEngine();
    WaterAgeSourcesDialog dlg(e, nullptr);

    auto *add = dlg.findChild<QPushButton *>(QStringLiteral("wa_addBtn"));
    QVERIFY(add);
    add->click();

    auto *tbl = dlg.findChild<QTableWidget *>(QStringLiteral("wa_overrideTable"));
    QVERIFY(tbl);
    QCOMPARE(tbl->rowCount(), 1);

    auto *srcCombo = qobject_cast<QComboBox *>(tbl->cellWidget(0, 0));
    QVERIFY(srcCombo);
    // The engine refuses NODE scope for anything but these two (A1a rule);
    // an editor that offered more would let a user author a table the file
    // parser rejects on reload.
    QCOMPARE(srcCombo->count(), 2);
    QVector<int> offered;
    for (int i = 0; i < srcCombo->count(); ++i)
        offered.append(srcCombo->itemData(i).toInt());
    QVERIFY(offered.contains(int(SWMM_AGE_SRC_DWF)));
    QVERIFY(offered.contains(int(SWMM_AGE_SRC_EXTERNAL_INFLOW)));
    QVERIFY(!offered.contains(int(SWMM_AGE_SRC_GW)));
    QVERIFY(!offered.contains(int(SWMM_AGE_SRC_INITIAL_STATE)));

    // The node combo must be populated from the engine, not left empty.
    auto *nodeCombo = qobject_cast<QComboBox *>(tbl->cellWidget(0, 1));
    QVERIFY(nodeCombo);
    QCOMPARE(nodeCombo->count(), 2);
    QCOMPARE(nodeCombo->itemText(0), QStringLiteral("J0"));

    swmm_engine_destroy(e);
}

/** @brief Verify duplicate source/node keys prevent global writes and staged deletions as well as override writes.
 * Checks retained draft values, focused validation error and exact engine snapshot, then corrects the node and confirms the draft commits. */
void TestWaterAgeSourcesDialog::duplicateOverrideRefusesAllWritesAndAllowsCorrection()
{
    SWMM_Engine e = makeAgeEngine();
    QCOMPARE(swmm_water_age_set_override(e, SWMM_AGE_SRC_DWF, 0, 4.0), SWMM_OK);
    QCOMPARE(swmm_water_age_set_override(e, SWMM_AGE_SRC_EXTERNAL_INFLOW, 1, 9.0), SWMM_OK);
    const auto before = engineAgeState(e);
    WaterAgeSourcesDialog dlg(e, nullptr);
    auto *table = dlg.findChild<QTableWidget *>(QStringLiteral("wa_overrideTable"));
    auto *add = dlg.findChild<QPushButton *>(QStringLiteral("wa_addBtn"));
    auto *remove = dlg.findChild<QPushButton *>(QStringLiteral("wa_removeBtn"));
    QVERIFY(table && add && remove);
    QCOMPARE(table->rowCount(), 2);
    // Stage a deletion as well as a global edit: invalid overrides must not
    // allow either earlier write phase to run.
    table->setCurrentCell(1, 0);
    remove->click();
    add->click();
    auto *source = qobject_cast<QComboBox *>(table->cellWidget(1, 0));
    auto *node = qobject_cast<QComboBox *>(table->cellWidget(1, 1));
    auto *hours = qobject_cast<QDoubleSpinBox *>(table->cellWidget(1, 2));
    QVERIFY(source && node && hours);
    source->setCurrentIndex(source->findData(int(SWMM_AGE_SRC_DWF)));
    node->setCurrentIndex(node->findData(0));
    hours->setValue(7.5);
    globalSpin(dlg, SWMM_AGE_SRC_GW)->setValue(6.0);
    dlg.show();
    dlg.activateWindow();
    QTest::qWait(1);
    clickOk(dlg);

    QVERIFY(dlg.isVisible());
    QCOMPARE(dlg.wroteAnyChanges(), false);
    QCOMPARE(dlg.lastWriteCount(), 0);
    QCOMPARE(engineAgeState(e), before);
    QCOMPARE(table->rowCount(), 2);
    QCOMPARE(hours->value(), 7.5);
    QCOMPARE(globalSpin(dlg, SWMM_AGE_SRC_GW)->value(), 6.0);
    auto *error = dlg.findChild<QLabel *>(QStringLiteral("wa_validationError"));
    QVERIFY(error && !error->text().isEmpty());
    QTRY_VERIFY(source->hasFocus());

    node->setCurrentIndex(node->findData(1));
    clickOk(dlg);
    QCOMPARE(dlg.result(), int(QDialog::Accepted));
    QVERIFY(dlg.wroteAnyChanges());
    QVERIFY(error->text().isEmpty());
    double global = 0.0;
    QCOMPARE(swmm_water_age_get_global_source(e, SWMM_AGE_SRC_GW, &global), SWMM_OK);
    QCOMPARE(global, 6.0);
    int count = 0;
    QCOMPARE(swmm_water_age_override_count(e, &count), SWMM_OK);
    QCOMPARE(count, 2);
    bool foundCorrected = false;
    for (int i = 0; i < count; ++i) {
        int src = -1, nd = -1;
        double age = 0.0;
        QCOMPARE(swmm_water_age_get_override(e, i, &src, &nd, &age), SWMM_OK);
        QCOMPARE(src, int(SWMM_AGE_SRC_DWF));
        if (nd == 1) {
            QCOMPARE(age, 7.5);
            foundCorrected = true;
        }
    }
    QVERIFY(foundCorrected);
    swmm_engine_destroy(e);
}

/** @brief Register missing source and missing node selections in an override row. */
void TestWaterAgeSourcesDialog::missingSelectionRefusesAllWritesAndAllowsCorrection_data()
{
    QTest::addColumn<int>("column");
    QTest::newRow("missing-source") << 0;
    QTest::newRow("missing-node") << 1;
}

/** @brief Verify an unselected override key rejects every write while preserving a valid negative extraction age in the draft.
 * Checks focused validation feedback and exact engine state, corrects the selected key and verifies the -2.5-hour override commits. */
void TestWaterAgeSourcesDialog::missingSelectionRefusesAllWritesAndAllowsCorrection()
{
    QFETCH(int, column);
    SWMM_Engine e = makeAgeEngine();
    QCOMPARE(swmm_water_age_set_override(e, SWMM_AGE_SRC_DWF, 1, 4.0), SWMM_OK);
    const auto before = engineAgeState(e);
    WaterAgeSourcesDialog dlg(e, nullptr);
    auto *table = dlg.findChild<QTableWidget *>(QStringLiteral("wa_overrideTable"));
    QVERIFY(table);
    auto *selection = qobject_cast<QComboBox *>(table->cellWidget(0, column));
    auto *hours = qobject_cast<QDoubleSpinBox *>(table->cellWidget(0, 2));
    QVERIFY(selection && hours);
    selection->setCurrentIndex(-1);
    hours->setValue(-2.5); // Valid extraction age is retained through refusal.
    globalSpin(dlg, SWMM_AGE_SRC_GW)->setValue(3.0);
    dlg.show();
    dlg.activateWindow();
    QTest::qWait(1);
    clickOk(dlg);

    QVERIFY(dlg.isVisible());
    QCOMPARE(dlg.wroteAnyChanges(), false);
    QCOMPARE(dlg.lastWriteCount(), 0);
    QCOMPARE(engineAgeState(e), before);
    QCOMPARE(selection->currentIndex(), -1);
    QCOMPARE(hours->value(), -2.5);
    auto *error = dlg.findChild<QLabel *>(QStringLiteral("wa_validationError"));
    QVERIFY(error && !error->text().isEmpty());
    QTRY_VERIFY(selection->hasFocus());

    selection->setCurrentIndex(selection->findData(column == 0 ? int(SWMM_AGE_SRC_DWF) : 1));
    clickOk(dlg);
    QCOMPARE(dlg.result(), int(QDialog::Accepted));
    QVERIFY(dlg.wroteAnyChanges());
    QVERIFY(error->text().isEmpty());
    int count = 0, source = -1, nd = -1;
    double age = 0.0;
    QCOMPARE(swmm_water_age_override_count(e, &count), SWMM_OK);
    QCOMPARE(count, 1);
    QCOMPARE(swmm_water_age_get_override(e, 0, &source, &nd, &age), SWMM_OK);
    QCOMPARE(source, int(SWMM_AGE_SRC_DWF));
    QCOMPARE(nd, 1);
    QCOMPARE(age, -2.5);
    swmm_engine_destroy(e);
}

/** @brief Register Cancel-button and Escape dismissal of an invalid duplicate-override draft. */
void TestWaterAgeSourcesDialog::invalidDraftDismissal_data()
{
    QTest::addColumn<bool>("escape");
    QTest::newRow("cancel-button") << false;
    QTest::newRow("escape") << true;
}

/** @brief Verify dismissing an invalid draft closes rejected without writes or engine-state changes. */
void TestWaterAgeSourcesDialog::invalidDraftDismissal()
{
    QFETCH(bool, escape);
    SWMM_Engine e = makeAgeEngine();
    QCOMPARE(swmm_water_age_set_override(e, SWMM_AGE_SRC_DWF, 0, 4.0), SWMM_OK);
    const auto before = engineAgeState(e);
    WaterAgeSourcesDialog dlg(e, nullptr);
    auto *add = dlg.findChild<QPushButton *>(QStringLiteral("wa_addBtn"));
    QVERIFY(add);
    add->click(); // Defaults duplicate the existing DWF/J0 override.
    globalSpin(dlg, SWMM_AGE_SRC_GW)->setValue(6.0);
    dlg.show();
    if (escape) {
        QTest::keyClick(&dlg, Qt::Key_Escape);
    } else {
        auto *buttons = dlg.findChild<QDialogButtonBox *>();
        QVERIFY(buttons && buttons->button(QDialogButtonBox::Cancel));
        buttons->button(QDialogButtonBox::Cancel)->click();
    }
    QCOMPARE(dlg.result(), int(QDialog::Rejected));
    QVERIFY(!dlg.isVisible());
    QCOMPARE(dlg.wroteAnyChanges(), false);
    QCOMPARE(dlg.lastWriteCount(), 0);
    QCOMPARE(engineAgeState(e), before);
    swmm_engine_destroy(e);
}

/** @brief Verify accessible table/editor names, values and row/field descriptions remain accurate after deleting the first override row.
 * Allows native combo interfaces to expose current text as Name while requiring row context in Description. */
void TestWaterAgeSourcesDialog::tableControlsExposeAccessibleIdentityAfterRemoval()
{
    SWMM_Engine e = makeAgeEngine();
    WaterAgeSourcesDialog dlg(e, nullptr);
    auto *globals = dlg.findChild<QTableWidget *>(QStringLiteral("wa_globalTable"));
    auto *overrides = dlg.findChild<QTableWidget *>(QStringLiteral("wa_overrideTable"));
    auto *add = dlg.findChild<QPushButton *>(QStringLiteral("wa_addBtn"));
    auto *remove = dlg.findChild<QPushButton *>(QStringLiteral("wa_removeBtn"));
    QVERIFY(globals && overrides && add && remove);
    for (auto *table : {globals, overrides}) {
        auto *iface = QAccessible::queryAccessibleInterface(table);
        QVERIFY(iface);
        QCOMPARE(iface->role(), QAccessible::Table);
        QVERIFY(!iface->text(QAccessible::Name).isEmpty());
    }
    QVERIFY(globals->accessibleName() != overrides->accessibleName());
    for (int row = 0; row < globals->rowCount(); ++row) {
        auto *iface = QAccessible::queryAccessibleInterface(globals->cellWidget(row, 1));
        QVERIFY(iface);
        QVERIFY(iface->text(QAccessible::Name).contains(globals->item(row, 0)->text()));
    }
    add->click();
    add->click();
    const QStringList fields{QStringLiteral("source"), QStringLiteral("node"),
                             QStringLiteral("age")};
    for (int row = 0; row < 2; ++row) {
        for (int column = 0; column < 3; ++column) {
            auto *editor = overrides->cellWidget(row, column);
            auto *iface = QAccessible::queryAccessibleInterface(editor);
            QVERIFY(iface);
            const QString name = iface->text(QAccessible::Name);
            const QString description = iface->text(QAccessible::Description);
            const QString diagnostic =
                QStringLiteral(
                    "row=%1 column=%2 interfaceName='%3' accessibleName='%4' description='%5' value='%6'")
                    .arg(row)
                    .arg(column)
                    .arg(name, editor->accessibleName(), description,
                         iface->text(QAccessible::Value));
            QVERIFY2(description.contains(QString::number(row + 1)), qPrintable(diagnostic));
            QVERIFY2(description.contains(fields[column], Qt::CaseInsensitive),
                     qPrintable(diagnostic));
            if (auto *combo = qobject_cast<QComboBox *>(editor)) {
                // Native combo interfaces may expose the selected item as
                // Name; row/field context belongs in Description as well.
                QVERIFY2(name == combo->currentText() || name == editor->accessibleName(),
                         qPrintable(diagnostic));
                QVERIFY2(iface->text(QAccessible::Value) == combo->currentText(),
                         qPrintable(diagnostic));
            } else {
                QVERIFY2(name.contains(QString::number(row + 1)), qPrintable(diagnostic));
                QVERIFY2(name.contains(fields[column], Qt::CaseInsensitive),
                         qPrintable(diagnostic));
            }
        }
    }
    overrides->setCurrentCell(0, 0);
    remove->click();
    QCOMPARE(overrides->rowCount(), 1);
    for (int column = 0; column < 3; ++column) {
        auto *editor = overrides->cellWidget(0, column);
        auto *iface = QAccessible::queryAccessibleInterface(editor);
        QVERIFY(iface);
        const QString name = iface->text(QAccessible::Name);
        const QString description = iface->text(QAccessible::Description);
        const QString diagnostic =
            QStringLiteral(
                "after removal row=0 column=%1 interfaceName='%2' accessibleName='%3' description='%4' value='%5'")
                .arg(column)
                .arg(name, editor->accessibleName(), description, iface->text(QAccessible::Value));
        QVERIFY2(description.contains(QStringLiteral("1")), qPrintable(diagnostic));
        QVERIFY2(!description.contains(QStringLiteral("2")), qPrintable(diagnostic));
        QVERIFY2(description.contains(fields[column], Qt::CaseInsensitive), qPrintable(diagnostic));
        if (auto *combo = qobject_cast<QComboBox *>(editor)) {
            QVERIFY2(name == combo->currentText() || name == editor->accessibleName(),
                     qPrintable(diagnostic));
            QVERIFY2(iface->text(QAccessible::Value) == combo->currentText(),
                     qPrintable(diagnostic));
        } else {
            QVERIFY2(name.contains(QStringLiteral("1")), qPrintable(diagnostic));
            QVERIFY2(!name.contains(QStringLiteral("2")), qPrintable(diagnostic));
            QVERIFY2(name.contains(fields[column], Qt::CaseInsensitive), qPrintable(diagnostic));
        }
    }
    swmm_engine_destroy(e);
}

/** @brief Verify Add and Remove buttons are neither default nor auto-default, preventing Enter from accidentally changing rows. */
void TestWaterAgeSourcesDialog::rowActionsCannotBecomeEnterDefault()
{
    SWMM_Engine e = makeAgeEngine();
    WaterAgeSourcesDialog dlg(e, nullptr);
    for (const auto &name : {QStringLiteral("wa_addBtn"), QStringLiteral("wa_removeBtn")}) {
        auto *button = dlg.findChild<QPushButton *>(name);
        QVERIFY(button);
        QVERIFY(!button->autoDefault());
        QVERIFY(!button->isDefault());
    }
    swmm_engine_destroy(e);
}

/** @brief Register no edit, unrelated global edit and explicit replacement of a rounded-display age. */
void TestWaterAgeSourcesDialog::exactValuesSurviveRoundedDisplay_data()
{
    QTest::addColumn<QString>("edit");
    for (const char *name : {"none", "unrelated", "explicit"})
        QTest::newRow(name) << QString::fromLatin1(name);
}

/** @brief Verify untouched global/override ages retain their exact stored precision and only explicit edits replace values.
 * Checks no-op acceptance reports zero writes and unrelated edits do not round the original ages. */
void TestWaterAgeSourcesDialog::exactValuesSurviveRoundedDisplay()
{
    QFETCH(QString, edit);
    SWMM_Engine e = makeAgeEngine();
    QCOMPARE(swmm_water_age_set_global_source(e, SWMM_AGE_SRC_GW, 1.23456789), SWMM_OK);
    QCOMPARE(swmm_water_age_set_override(e, SWMM_AGE_SRC_DWF, 0, 2.34567891), SWMM_OK);
    double originalGlobal = 0, originalOverride = 0;
    swmm_water_age_get_global_source(e, SWMM_AGE_SRC_GW, &originalGlobal);
    swmm_water_age_get_override(e, 0, nullptr, nullptr, &originalOverride);
    WaterAgeSourcesDialog dlg(e);
    if (edit == "unrelated")
        globalSpin(dlg, SWMM_AGE_SRC_RDII)->setValue(9.0);
    if (edit == "explicit")
        globalSpin(dlg, SWMM_AGE_SRC_GW)->setValue(8.125);
    clickOk(dlg);
    double actual = 0;
    QCOMPARE(swmm_water_age_get_global_source(e, SWMM_AGE_SRC_GW, &actual), SWMM_OK);
    QCOMPARE(actual, edit == "explicit" ? 8.125 : originalGlobal);
    QCOMPARE(swmm_water_age_get_override(e, 0, nullptr, nullptr, &actual), SWMM_OK);
    QCOMPARE(actual, originalOverride);
    QCOMPARE(dlg.wroteAnyChanges(), edit != "none");
    if (edit == "none")
        QCOMPARE(dlg.lastWriteCount(), 0);
    swmm_engine_destroy(e);
}

/** @brief Verify engine invalidation disables/hides the editor and a later acceptance signal cannot reuse a destroyed handle. */
void TestWaterAgeSourcesDialog::invalidationDiscardsDraftAndGuardsLaterSignals()
{
    SWMM_Engine e = makeAgeEngine();
    WaterAgeSourcesDialog dlg(e);
    dlg.show();
    QVERIFY(QMetaObject::invokeMethod(&dlg, "invalidateEngine", Qt::DirectConnection));
    QVERIFY(!dlg.isEnabled());
    QVERIFY(!dlg.isVisible());
    swmm_engine_destroy(e);
    // A queued/direct accepted signal after model closure cannot reuse the
    // original handle or change the rejected result.
    QVERIFY(QMetaObject::invokeMethod(&dlg, "onAccept", Qt::DirectConnection));
    QCOMPARE(dlg.result(), int(QDialog::Rejected));
    QVERIFY(!dlg.wroteAnyChanges());
}

QTEST_MAIN(TestWaterAgeSourcesDialog)
#include "test_wateragesourcesdialog.moc"
