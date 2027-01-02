/**
 * @file      test_reactionsystemeditor.cpp
 * @brief     G-B2/G-C1 — the Reaction System editor, driven through its widgets.
 *
 * @details Dependency-light (Qt Widgets + the swmm_reaction_* /
 *          swmm_process_component_* ABI), constructed against a synthetic
 *          BUILDING engine — the WaterAgeSourcesDialog contract.
 *
 *          The claims:
 *          1. Structured CRUD reaches the engine: species add (duplicate
 *             refused with a status message), coefficient add, term add,
 *             expression set through the table.
 *          2. MVC sync into the File tab: a structured edit is visible in
 *             the serialized text on entry (D-GC1).
 *          3. Reverse sync: text edited on the File tab lands in the
 *             engine when leaving the tab.
 *          4. Bad text gates the tab switch; Discard restores
 *             the canonical text and unblocks.
 *          5. Per-element initial rows commit; species removal refusal
 *             (still referenced) reports rather than corrupting.
 *          6. Sources opens whole-file editing and preserves the extended sections.
 *          7. The Expressions switch shows one scope at a time, groundwater laws reach the
 *             engine from their own table, and a refused law leaves the old system.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/dialogs/reactionsystemeditordialog.h"
#include "ui/widgets/reactionexpressionedit.h"

#include <openswmm/engine/openswmm_2d.h>
#include <openswmm/engine/openswmm_engine.h>

#include <QAction>
#include <QClipboard>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QGuiApplication>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QObject>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QTabWidget>
#include <QTest>

using OpenSWMMVis::ReactionSystemEditorDialog;

namespace
{

/**
 *
 * @brief Allocate a BUILDING engine and attempt to add two junctions, a conduit and TSS
 * pollutant.
 * @return Caller-owned native engine, released with swmm_engine_destroy(). Debug-asserts
 * allocation; individual add statuses are unchecked, and release builds have no explicit
 * null guard. No link endpoints, initialization or simulation are configured.
 *
 */
SWMM_Engine makeEngine()
{
    SWMM_Engine e = swmm_engine_new();
    Q_ASSERT(e != nullptr);
    swmm_node_add(e, "J0", 0 /*JUNCTION*/);
    swmm_node_add(e, "J1", 0 /*JUNCTION*/);
    swmm_link_add(e, "C1", 0 /*CONDUIT*/);
    swmm_pollutant_add(e, "TSS", 0 /*MG/L*/);
    return e;
}

/**
 *
 * @brief Find a named descendant reaction-editor control using Qt's recursive typed lookup.
 * @tparam T QObject-derived control type.
 * @param dlg Borrowed live editor containing the controls.
 * @param name Borrowed Latin-1 object name, consumed during lookup.
 * @return Borrowed first child or null; no assertion here. Test callers assume required
 * controls exist. Lifetime follows the dialog; no ownership transfer or click.
 *
 */
template <typename T> T *child(ReactionSystemEditorDialog &dlg, const char *name)
{
    return dlg.findChild<T *>(QLatin1String(name));
}

/// The non-blank [REACTION_SUBSURFACE] rows as the engine writes them, words split by one space.
QStringList groundwaterRows(SWMM_Engine e)
{
    QByteArray text(65536, '\0');
    int need = 0;
    if (swmm_reactions_serialize(e, text.data(), int(text.size()), &need) != SWMM_OK)
        return {QStringLiteral("not serialized")};
    QStringList rows;
    bool inside = false;
    for (const QString &line : QString::fromUtf8(text.constData()).split(QLatin1Char('\n'))) {
        const QString row = line.section(QLatin1Char(';'), 0, 0).simplified();
        if (row.startsWith(QLatin1Char('[')))
            inside = row == QLatin1String("[REACTION_SUBSURFACE]");
        else if (inside && !row.isEmpty())
            rows << row;
    }
    return rows;
}

/// The texts of the chips beside "Variables you can use".
QStringList variables(ReactionSystemEditorDialog &dlg)
{
    QStringList names;
    for (const auto *chip : dlg.findChildren<QLabel *>(QStringLiteral("rx_variable")))
        names << chip->text();
    names.sort();
    return names;
}

} // namespace

class TestReactionSystemEditor : public QObject
{
    Q_OBJECT
private slots:
    void duplicateIdentityDoesNotOverwriteSavedRows();
    void invalidationStopsExpressionEditorsAndLateWrites();
    void constructsWithNullEngine();
    void structuredCrudReachesEngine();
    void fileTabShowsStructuredEdits();
    void fileTabEditsReachEngine();
    void badTextGatesTheTabSwitch();
    void initOverridesCommit();
    void sourcesTabOpensConfiguration();
    void sourceTablesApplyAtomicallyAndRetainUnownedReactorSections();
    void extendedSectionsSurviveFileAndStructuredEdits();
    void survivingOverrideRemainsEditable();
    void removingUncommittedRowPreservesOtherOverride();
    void changingOverrideIdentityReplacesOriginal();
    void scopeSwitchShowsOneScope();
    void addAndRemovePipeAndTankRows();
    void groundwaterLawsReachEngine();
    void groundwaterChoicesFollowTheModel();
    void refusedGroundwaterLawKeepsTheOldSystem();
    void pastedGroundwaterRowsAreAdded();
    void variablesAreTheOnesTheEngineAccepts();
    void saveIsPrimaryAndEnterAddsTheTypedName();
};

/**
 *
 * @brief Require null-engine construction to leave wroteAnyChanges false.
 * Does not invoke editing controls, show the dialog or test late engine attachment.
 *
 */
void TestReactionSystemEditor::constructsWithNullEngine()
{
    ReactionSystemEditorDialog dlg(nullptr, nullptr);
    QCOMPARE(dlg.wroteAnyChanges(), false);
}

/**
 *
 * @brief Require widget-driven species/coefficient/term creation and expression edits to reach
 * native state.
 * Checks duplicate species refusal/status, pipe RATE expression text/form, referenced
 * species removal refusal and wroteAnyChanges. No reaction evaluation or hydraulic run;
 * raw engine is destroyed on the success path while the dialog still exists.
 *
 */
void TestReactionSystemEditor::structuredCrudReachesEngine()
{
    SWMM_Engine e = makeEngine();
    ReactionSystemEditorDialog dlg(e, nullptr);

    // Species add.
    child<QLineEdit>(dlg, "rx_newSpeciesName")->setText(QStringLiteral("HOCL"));
    child<QPushButton>(dlg, "rx_addSpeciesBtn")->click();
    QCOMPARE(swmm_reaction_species_count(e), 1);
    QCOMPARE(child<QTableWidget>(dlg, "rx_speciesTable")->rowCount(), 1);

    // Duplicate refused, with a status message.
    child<QLineEdit>(dlg, "rx_newSpeciesName")->setText(QStringLiteral("HOCL"));
    child<QPushButton>(dlg, "rx_addSpeciesBtn")->click();
    QCOMPARE(swmm_reaction_species_count(e), 1);
    QVERIFY(!child<QLabel>(dlg, "rx_status")->text().isEmpty());

    // Coefficient + term.
    child<QLineEdit>(dlg, "rx_newCoeffName")->setText(QStringLiteral("k1"));
    child<QPushButton>(dlg, "rx_addCoeffBtn")->click();
    QCOMPARE(swmm_reaction_coeff_count(e), 1);
    child<QLineEdit>(dlg, "rx_newTermName")->setText(QStringLiteral("AMM"));
    child<QPushButton>(dlg, "rx_addTermBtn")->click();
    QCOMPARE(swmm_reaction_term_count(e), 1);

    // Expression through the table (row 0 = HOCL/Pipes, column 3).
    auto *exprTable = child<QTableWidget>(dlg, "rx_exprTable");
    QCOMPARE(exprTable->rowCount(), 2); // 1 species x 2 scopes
    exprTable->item(0, 3)->setText(QStringLiteral("-0.1 * HOCL"));
    int form = -1;
    char expr[256];
    QCOMPARE(swmm_reaction_expr_get(e, SWMM_RXN_SCOPE_PIPE, 0, &form, expr, 256), SWMM_OK);
    QCOMPARE(form, SWMM_RXN_FORM_RATE);
    QCOMPARE(QString::fromUtf8(expr), QStringLiteral("-0.1 * HOCL"));

    // Species removal refused while referenced.
    auto *speciesTable = child<QTableWidget>(dlg, "rx_speciesTable");
    speciesTable->setCurrentCell(0, 0);
    child<QPushButton>(dlg, "rx_removeSpeciesBtn")->click();
    QCOMPARE(swmm_reaction_species_count(e), 1); // survived
    QVERIFY(child<QLabel>(dlg, "rx_status")->text().contains(QStringLiteral("references")));

    QVERIFY(dlg.wroteAnyChanges());
    swmm_engine_destroy(e);
}

/**
 *
 * @brief Require entering File after adding ZED to display the name and REACTION_SPECIES section.
 * Checks serialized text contains both, without comparing full text, writing a file or
 * leaving File with a new text draft.
 *
 */
void TestReactionSystemEditor::fileTabShowsStructuredEdits()
{
    SWMM_Engine e = makeEngine();
    ReactionSystemEditorDialog dlg(e, nullptr);
    child<QLineEdit>(dlg, "rx_newSpeciesName")->setText(QStringLiteral("ZED"));
    child<QPushButton>(dlg, "rx_addSpeciesBtn")->click();

    auto *tabs = child<QTabWidget>(dlg, "rx_tabs");
    const int fileIdx = tabs->count() - 2; // File is before Sources
    tabs->setCurrentIndex(fileIdx);
    const QString text = child<QPlainTextEdit>(dlg, "rx_fileEdit")->toPlainText();
    QVERIFY2(text.contains(QStringLiteral("ZED")),
             "structured edit must be visible on the File tab");
    QVERIFY(text.contains(QStringLiteral("[REACTION_SPECIES]")));
    swmm_engine_destroy(e);
}

/**
 *
 * @brief Require leaving File to apply an appended kx coefficient with value0.5 and permit the
 * tab switch.
 * Checks native coefficient count/name/value; does not check is-parameter flag, file I/O
 * or numerical reaction evaluation.
 *
 */
void TestReactionSystemEditor::fileTabEditsReachEngine()
{
    SWMM_Engine e = makeEngine();
    ReactionSystemEditorDialog dlg(e, nullptr);
    child<QLineEdit>(dlg, "rx_newSpeciesName")->setText(QStringLiteral("ZED"));
    child<QPushButton>(dlg, "rx_addSpeciesBtn")->click();

    auto *tabs = child<QTabWidget>(dlg, "rx_tabs");
    const int fileIdx = tabs->count() - 2;
    tabs->setCurrentIndex(fileIdx);
    auto *edit = child<QPlainTextEdit>(dlg, "rx_fileEdit");
    QString text = edit->toPlainText();
    text += QStringLiteral("\n[REACTION_COEFFICIENTS]\nPARAMETER kx 0.5\n");
    edit->setPlainText(text);
    tabs->setCurrentIndex(0); // leave: applies
    QCOMPARE(tabs->currentIndex(), 0);
    QCOMPARE(swmm_reaction_coeff_count(e), 1);
    char name[64];
    int is_param = 0;
    double v = 0;
    QCOMPARE(swmm_reaction_coeff_get(e, 0, name, 64, &is_param, &v), SWMM_OK);
    QCOMPARE(QString::fromUtf8(name), QStringLiteral("kx"));
    QCOMPARE(v, 0.5);
    swmm_engine_destroy(e);
}

/**
 *
 * @brief Require an invalid one-argument MIN expression to keep File selected until Discard.
 * Checks MIN diagnostic, then successful switch after discarding text; does not click
 * Close or separately compare the restored canonical document.
 *
 */
void TestReactionSystemEditor::badTextGatesTheTabSwitch()
{
    SWMM_Engine e = makeEngine();
    ReactionSystemEditorDialog dlg(e, nullptr);
    child<QLineEdit>(dlg, "rx_newSpeciesName")->setText(QStringLiteral("ZED"));
    child<QPushButton>(dlg, "rx_addSpeciesBtn")->click();

    auto *tabs = child<QTabWidget>(dlg, "rx_tabs");
    const int fileIdx = tabs->count() - 2;
    tabs->setCurrentIndex(fileIdx);
    auto *edit = child<QPlainTextEdit>(dlg, "rx_fileEdit");
    edit->setPlainText(edit->toPlainText() + QStringLiteral("\n[REACTION_PIPES]\n"
                                                            "RATE ZED MIN(ZED)\n"));
    tabs->setCurrentIndex(0);
    QVERIFY2(tabs->currentIndex() == fileIdx, "bad text must gate the tab switch");
    QVERIFY(child<QLabel>(dlg, "rx_fileStatus")->text().contains(QStringLiteral("MIN")));

    // Discard restores the canonical text and unblocks.
    child<QPushButton>(dlg, "rx_discardTextBtn")->click();
    tabs->setCurrentIndex(0);
    QCOMPARE(tabs->currentIndex(), 0);
    swmm_engine_destroy(e);
}

/**
 *
 * @brief Require editing a newly added initial override to commit value1.25 and removal to delete
 * its native row.
 * Checks one table/native row then zero native rows; scope/element/species outputs are
 * read but not compared. No file round trip or simulation.
 *
 */
void TestReactionSystemEditor::initOverridesCommit()
{
    SWMM_Engine e = makeEngine();
    ReactionSystemEditorDialog dlg(e, nullptr);
    child<QLineEdit>(dlg, "rx_newSpeciesName")->setText(QStringLiteral("HOCL"));
    child<QPushButton>(dlg, "rx_addSpeciesBtn")->click();

    child<QPushButton>(dlg, "rx_addInitBtn")->click();
    auto *tbl = child<QTableWidget>(dlg, "rx_initOverrideTable");
    QCOMPARE(tbl->rowCount(), 1);
    auto *spin = qobject_cast<QDoubleSpinBox *>(tbl->cellWidget(0, 3));
    QVERIFY(spin);
    spin->setValue(1.25); // commits the row
    QCOMPARE(swmm_reaction_init_elem_count(e), 1);
    int il = -1, ei = -1, si = -1;
    double v = 0;
    QCOMPARE(swmm_reaction_init_elem_get(e, 0, &il, &ei, &si, &v), SWMM_OK);
    QCOMPARE(v, 1.25);

    tbl->setCurrentCell(0, 0);
    child<QPushButton>(dlg, "rx_removeInitBtn")->click();
    QCOMPARE(swmm_reaction_init_elem_count(e), 0);
    swmm_engine_destroy(e);
}

/**
 *
 * @brief Require the enabled Sources tab's edit-configuration button to navigate to File.
 * Checks tab indices only, without opening a modal dialog or editing source values.
 *
 */
void TestReactionSystemEditor::sourcesTabOpensConfiguration()
{
    SWMM_Engine e = makeEngine();
    ReactionSystemEditorDialog dlg(e, nullptr);
    auto *tabs = child<QTabWidget>(dlg, "rx_tabs");
    QVERIFY(tabs->isTabEnabled(tabs->count() - 1));
    tabs->setCurrentIndex(tabs->count() - 1);
    child<QPushButton>(dlg, "rx_editSourcesBtn")->click();
    QCOMPARE(tabs->currentIndex(), tabs->count() - 2);
    swmm_engine_destroy(e);
}

/**
 *
 * @brief Require source/pattern drafts to commit together while retaining subcatchment reaction
 * text.
 * Accepts SETPOINT/pulse edits, captures canonical serialization, then makes source
 * value negative and pattern values different. Leaving Sources must be blocked and
 * native serialization remain exactly accepted text. Correcting source value permits
 * leaving; no separate final pattern-value assertion or reaction run.
 *
 */
void TestReactionSystemEditor::sourceTablesApplyAtomicallyAndRetainUnownedReactorSections()
{
    auto e = makeEngine();
    char error[1024] = {};
    QCOMPARE(swmm_reactions_apply_text(
                 e, "[REACTION_SPECIES]\nBULK A MG\n[REACTION_SUBCATCHMENTS]\nRATE A -0.01*A\n",
                 error, sizeof(error)),
             SWMM_OK);
    ReactionSystemEditorDialog dlg(e, nullptr);
    auto *tabs = child<QTabWidget>(dlg, "rx_tabs");
    tabs->setCurrentIndex(tabs->count() - 1);
    auto *sources = child<QTableWidget>(dlg, "rx_reaction_sourcesTable");
    auto *patterns = child<QTableWidget>(dlg, "rx_reaction_patternsTable");
    QVERIFY(sources);
    QVERIFY(patterns);
    sources->insertRow(0);
    patterns->insertRow(0);
    const QStringList values = {"SETPOINT", "J0", "A", "2", "pulse"};
    for (int c = 0; c < values.size(); ++c)
        sources->setItem(0, c, new QTableWidgetItem(values[c]));
    patterns->setItem(0, 0, new QTableWidgetItem("pulse"));
    patterns->setItem(0, 1, new QTableWidgetItem("1 0 2"));
    tabs->setCurrentIndex(tabs->count() - 2);
    QCOMPARE(tabs->currentIndex(), tabs->count() - 2);
    auto *file = child<QPlainTextEdit>(dlg, "rx_fileEdit");
    QVERIFY(file->toPlainText().contains("SETPOINT"));
    QVERIFY(file->toPlainText().contains("-0.01*A"));
    const QString accepted = file->toPlainText();
    tabs->setCurrentIndex(tabs->count() - 1);
    sources->item(0, 3)->setText("-5");
    patterns->item(0, 1)->setText("3 4");
    tabs->setCurrentIndex(0);
    QCOMPARE(tabs->currentIndex(), tabs->count() - 1);
    QVERIFY(!child<QLabel>(dlg, "rx_status")->text().isEmpty());
    // Both tables roll back together; the invalid draft remains editable.
    int count = 0;
    QCOMPARE(swmm_reactions_serialize(e, nullptr, 0, &count), SWMM_OK);
    QVERIFY(count > 0);
    QByteArray text(count, '\0');
    swmm_reactions_serialize(e, text.data(), count, &count);
    QCOMPARE(QString::fromUtf8(text.constData()), accepted);
    sources->item(0, 3)->setText("4");
    tabs->setCurrentIndex(0);
    QCOMPARE(tabs->currentIndex(), 0);
    swmm_engine_destroy(e);
}

/**
 *
 * @brief Require File and subsequent coefficient edits to retain extended
 * source/pattern/parameter/report/subcatchment sections.
 * Changes serialized source amount28.317 to56.634, applies text and sets coefficient3.
 * Checks section names, source token and native coefficient value; does not prove full
 * byte identity of each section or serialize to disk.
 *
 */
void TestReactionSystemEditor::extendedSectionsSurviveFileAndStructuredEdits()
{
    SWMM_Engine e = makeEngine();
    const char *text = "[REACTION_SPECIES]\nBULK A MG\n"
                       "[REACTION_COEFFICIENTS]\nPARAMETER k 1\n"
                       "[REACTION_PARAMETERS]\nNODE J0 k 2\n"
                       "[REACTION_PATTERNS]\npulse 1 0\n"
                       "[REACTION_SOURCES]\nMASS J0 A 28.317 pulse\n"
                       "[REACTION_REPORT]\nSPECIES ALL NO\n"
                       "[REACTION_SUBCATCHMENTS]\nRATE A -k * A\n";
    char error[512] = {};
    QCOMPARE(swmm_reactions_apply_text(e, text, error, sizeof(error)), SWMM_OK);
    ReactionSystemEditorDialog dlg(e, nullptr);
    auto *tabs = child<QTabWidget>(dlg, "rx_tabs");
    auto *file = child<QPlainTextEdit>(dlg, "rx_fileEdit");
    tabs->setCurrentIndex(tabs->count() - 2);
    QVERIFY(file->toPlainText().contains(QStringLiteral("[REACTION_SOURCES]")));
    QString edited = file->toPlainText();
    edited.replace(QStringLiteral("28.317"), QStringLiteral("56.634"));
    file->setPlainText(edited);
    tabs->setCurrentIndex(2); // applies text, then edit a structured coefficient
    QCOMPARE(tabs->currentIndex(), 2);
    child<QDoubleSpinBox>(dlg, "rx_coeffValue_0")->setValue(3);
    tabs->setCurrentIndex(tabs->count() - 2);
    const QString after = file->toPlainText();
    for (const auto &section : {"REACTION_SOURCES", "REACTION_PATTERNS", "REACTION_PARAMETERS",
                                "REACTION_REPORT", "REACTION_SUBCATCHMENTS"})
        QVERIFY(after.contains(QLatin1String(section)));
    QVERIFY(after.contains(QStringLiteral("56.634")));
    int param = 0;
    double value = 0;
    char name[64];
    QCOMPARE(swmm_reaction_coeff_get(e, 0, name, 64, &param, &value), SWMM_OK);
    QCOMPARE(value, 3.0);
    swmm_engine_destroy(e);
}

/**
 *
 * @brief Require deleting the first saved override to leave the second row mapped to its original
 * native element.
 * Edits the surviving row to7.5 and checks one native row for element1; no engine reorder,
 * file persistence or undo operation.
 *
 */
void TestReactionSystemEditor::survivingOverrideRemainsEditable()
{
    SWMM_Engine e = makeEngine();
    QCOMPARE(swmm_reaction_species_add(e, "HOCL", 0, "MG", 0, 0), SWMM_OK);
    QCOMPARE(swmm_reaction_init_elem_set(e, 0, 0, 0, 1.25), SWMM_OK);
    QCOMPARE(swmm_reaction_init_elem_set(e, 0, 1, 0, 2.25), SWMM_OK);
    ReactionSystemEditorDialog dlg(e, nullptr);
    auto *table = child<QTableWidget>(dlg, "rx_initOverrideTable");
    QCOMPARE(table->rowCount(), 2);
    table->setCurrentCell(0, 0);
    child<QPushButton>(dlg, "rx_removeInitBtn")->click();
    QCOMPARE(table->rowCount(), 1);
    qobject_cast<QDoubleSpinBox *>(table->cellWidget(0, 3))->setValue(7.5);
    QCOMPARE(swmm_reaction_init_elem_count(e), 1);
    int scope = -1, element = -1, species = -1;
    double value = 0;
    QCOMPARE(swmm_reaction_init_elem_get(e, 0, &scope, &element, &species, &value), SWMM_OK);
    QCOMPARE(element, 1);
    QCOMPARE(value, 7.5);
    swmm_engine_destroy(e);
}

/**
 *
 * @brief Require deleting an uncommitted draft row to preserve the other committed initial
 * override.
 * Creates two drafts, commits the second to element1/value7.5, deletes the first and
 * checks one table/native row with that identity/value; no undo or serialization.
 *
 */
void TestReactionSystemEditor::removingUncommittedRowPreservesOtherOverride()
{
    SWMM_Engine e = makeEngine();
    QCOMPARE(swmm_reaction_species_add(e, "HOCL", 0, "MG", 0, 0), SWMM_OK);
    ReactionSystemEditorDialog dlg(e, nullptr);
    child<QPushButton>(dlg, "rx_addInitBtn")->click();
    child<QPushButton>(dlg, "rx_addInitBtn")->click();
    auto *table = child<QTableWidget>(dlg, "rx_initOverrideTable");
    qobject_cast<QComboBox *>(table->cellWidget(1, 1))->setCurrentIndex(1);
    qobject_cast<QDoubleSpinBox *>(table->cellWidget(1, 3))->setValue(7.5);
    QCOMPARE(swmm_reaction_init_elem_count(e), 1);
    table->setCurrentCell(0, 0);
    child<QPushButton>(dlg, "rx_removeInitBtn")->click();
    QCOMPARE(table->rowCount(), 1);
    QCOMPARE(swmm_reaction_init_elem_count(e), 1);
    int scope = -1, element = -1, species = -1;
    double value = 0;
    QCOMPARE(swmm_reaction_init_elem_get(e, 0, &scope, &element, &species, &value), SWMM_OK);
    QCOMPARE(element, 1);
    QCOMPARE(value, 7.5);
    swmm_engine_destroy(e);
}

/**
 *
 * @brief Require changing a saved row's element selection to replace its original identity
 * without adding a second row.
 * Checks one native override at element1/value7.5; no duplicate-identity conflict here.
 *
 */
void TestReactionSystemEditor::changingOverrideIdentityReplacesOriginal()
{
    SWMM_Engine e = makeEngine();
    QCOMPARE(swmm_reaction_species_add(e, "HOCL", 0, "MG", 0, 0), SWMM_OK);
    QCOMPARE(swmm_reaction_init_elem_set(e, 0, 0, 0, 1.25), SWMM_OK);
    ReactionSystemEditorDialog dlg(e, nullptr);
    auto *table = child<QTableWidget>(dlg, "rx_initOverrideTable");
    qobject_cast<QComboBox *>(table->cellWidget(0, 1))->setCurrentIndex(1);
    qobject_cast<QDoubleSpinBox *>(table->cellWidget(0, 3))->setValue(7.5);
    QCOMPARE(swmm_reaction_init_elem_count(e), 1);
    int scope = -1, element = -1, species = -1;
    double value = 0;
    QCOMPARE(swmm_reaction_init_elem_get(e, 0, &scope, &element, &species, &value), SWMM_OK);
    QCOMPARE(element, 1);
    QCOMPARE(value, 7.5);
    swmm_engine_destroy(e);
}

/**
 *
 * @brief Require engine invalidation before destruction to disable dialog/expression editors and
 * stop delayed mutations.
 * Queues invalid expression/text, invokes invalidation, destroys engine, then exercises
 * validation/vocabulary/late-add calls and waits350ms. Requires unchanged-write flag and
 * Rejected result; does not rely on access to destroyed native storage.
 *
 */
void TestReactionSystemEditor::invalidationStopsExpressionEditorsAndLateWrites()
{
    SWMM_Engine e = makeEngine();
    ReactionSystemEditorDialog dlg(e, nullptr);
    auto *edit = new openswmmvis::ui::ReactionExpressionEdit(e, SWMM_RXN_SCOPE_PIPE, &dlg);
    edit->setPlainText(QStringLiteral("HGW + ("));
    child<QPlainTextEdit>(dlg, "rx_fileEdit")
        ->setPlainText(QStringLiteral("[REACTION_SPECIES]\nHOCL BULK MG\n"));
    QVERIFY(QMetaObject::invokeMethod(&dlg, "invalidateEngine", Qt::DirectConnection));
    swmm_engine_destroy(e);
    QVERIFY(!dlg.isEnabled());
    QVERIFY(!edit->isEnabled());
    edit->validateNow();
    edit->refreshVocabulary();
    QVERIFY(QMetaObject::invokeMethod(&dlg, "onAddInitOverride", Qt::DirectConnection));
    QTest::qWait(350);
    QVERIFY(!dlg.wroteAnyChanges());
    QCOMPARE(dlg.result(), int(QDialog::Rejected));
}

/**
 *
 * @brief Require a duplicate-identity draft to preserve both full-precision native values until
 * identity is corrected.
 * Attempts to retarget the second row to element0 and value7.5; checks original values,
 * unchanged-write flag and diagnostic. Restoring element1 commits7.5 and marks changes;
 * no file persistence or undo history is tested.
 *
 */
void TestReactionSystemEditor::duplicateIdentityDoesNotOverwriteSavedRows()
{
    SWMM_Engine e = makeEngine();
    QCOMPARE(swmm_reaction_species_add(e, "HOCL", 0, "MG", 0, 0), SWMM_OK);
    QCOMPARE(swmm_reaction_init_elem_set(e, 0, 0, 0, 1.234567891), SWMM_OK);
    QCOMPARE(swmm_reaction_init_elem_set(e, 0, 1, 0, 2.345678912), SWMM_OK);
    ReactionSystemEditorDialog dlg(e, nullptr);
    auto *table = child<QTableWidget>(dlg, "rx_initOverrideTable");
    qobject_cast<QComboBox *>(table->cellWidget(1, 1))->setCurrentIndex(0);
    qobject_cast<QDoubleSpinBox *>(table->cellWidget(1, 3))->setValue(7.5);
    QCOMPARE(swmm_reaction_init_elem_count(e), 2);
    int scope = -1, element = -1, species = -1;
    double value = 0;
    QCOMPARE(swmm_reaction_init_elem_get(e, 0, &scope, &element, &species, &value), SWMM_OK);
    QCOMPARE(value, 1.234567891);
    QCOMPARE(swmm_reaction_init_elem_get(e, 1, &scope, &element, &species, &value), SWMM_OK);
    QCOMPARE(value, 2.345678912);
    QVERIFY(!dlg.wroteAnyChanges());
    QVERIFY(!child<QLabel>(dlg, "rx_status")->text().isEmpty());
    qobject_cast<QComboBox *>(table->cellWidget(1, 1))->setCurrentIndex(1);
    QCOMPARE(swmm_reaction_init_elem_get(e, 1, &scope, &element, &species, &value), SWMM_OK);
    QCOMPARE(value, 7.5);
    QVERIFY(dlg.wroteAnyChanges());
    swmm_engine_destroy(e);
}

/**
 * @brief Require the switch to show the laws of one scope only, with that scope's sentence.
 */
void TestReactionSystemEditor::scopeSwitchShowsOneScope()
{
    SWMM_Engine e = makeEngine();
    char error[512] = {};
    QCOMPARE(swmm_reactions_apply_text(e,
                                       "[REACTION_SPECIES]\nBULK A MG\nBULK B MG\n"
                                       "[REACTION_PIPES]\nRATE A -0.1*A\n"
                                       "[REACTION_TANKS]\nRATE B -0.2*B\n"
                                       "[REACTION_SUBSURFACE]\n* UNSAT A RATE -0.3*A\n",
                                       error, sizeof(error)),
             SWMM_OK);
    ReactionSystemEditorDialog dlg(e, nullptr);
    auto *table = child<QTableWidget>(dlg, "rx_exprTable");
    auto *groundwater = child<QTableWidget>(dlg, "rx_groundwaterTable");
    const auto shown = [table] {
        QStringList rows;
        for (int row = 0; row < table->rowCount(); ++row)
            if (!table->isRowHidden(row))
                rows << table->item(row, 3)->text();
        return rows;
    };
    QVERIFY(child<QPushButton>(dlg, "rx_scopePipe")->isChecked());
    QCOMPARE(shown(), QStringList{QStringLiteral("-0.1*A")});
    QVERIFY(table->isColumnHidden(1)); // the switch already says which scope this is
    QVERIFY(!table->isHidden());
    QVERIFY(groundwater->isHidden());

    child<QPushButton>(dlg, "rx_scopeTank")->click();
    QCOMPARE(shown(), QStringList{QStringLiteral("-0.2*B")});

    child<QPushButton>(dlg, "rx_scopeGroundwater")->click();
    QVERIFY(table->isHidden());
    QVERIFY(!groundwater->isHidden());
    QCOMPARE(child<QLabel>(dlg, "rx_scopeText")->text(),
             QStringLiteral("Runs in the aquifer under the mesh. Pipe and tank reactions are "
                            "never used here."));
    QCOMPARE(groundwater->rowCount(), 1);
    const QStringList cells{QStringLiteral("A"), QStringLiteral("All cells"),
                            QStringLiteral("Unsaturated"), QStringLiteral("Rate"),
                            QStringLiteral("-0.3*A")};
    for (int column = 0; column < cells.size(); ++column)
        QCOMPARE(groundwater->item(0, column)->text(), cells[column]);
    QVERIFY(!dlg.wroteAnyChanges());
    swmm_engine_destroy(e);
}

/**
 * @brief Require Add Row to offer the species without a law in the shown scope, and Remove Rows
 * to clear the law in that scope only.
 */
void TestReactionSystemEditor::addAndRemovePipeAndTankRows()
{
    SWMM_Engine e = makeEngine();
    QCOMPARE(swmm_reaction_species_add(e, "A", 0, "MG", 0, 0), SWMM_OK);
    QCOMPARE(swmm_reaction_expr_set(e, SWMM_RXN_SCOPE_PIPE, 0, SWMM_RXN_FORM_RATE, "-0.1*A"),
             SWMM_OK);
    ReactionSystemEditorDialog dlg(e, nullptr);
    auto *table = child<QTableWidget>(dlg, "rx_exprTable");
    auto *add = child<QPushButton>(dlg, "rx_addExpression");
    QVERIFY(!add->isEnabled()); // the only species already reacts in pipes

    child<QPushButton>(dlg, "rx_scopeTank")->click();
    QVERIFY(table->isRowHidden(1));
    QVERIFY(add->isEnabled());
    QCOMPARE(add->menu()->actions().size(), 1);
    QCOMPARE(add->menu()->actions().first()->text(), QStringLiteral("A"));
    add->menu()->actions().first()->trigger();
    QTRY_VERIFY(!table->isRowHidden(1));
    QVERIFY(!add->isEnabled());
    QVERIFY(!dlg.wroteAnyChanges()); // nothing to write before there is an expression
    table->item(1, 3)->setText(QStringLiteral("-0.2*A"));
    int form = -1;
    char expr[256] = {};
    QCOMPARE(swmm_reaction_expr_get(e, SWMM_RXN_SCOPE_TANK, 0, &form, expr, 256), SWMM_OK);
    QCOMPARE(form, SWMM_RXN_FORM_RATE);
    QCOMPARE(QString::fromUtf8(expr), QStringLiteral("-0.2*A"));

    table->selectRow(1);
    child<QPushButton>(dlg, "rx_removeExpressions")->click();
    QCOMPARE(swmm_reaction_expr_get(e, SWMM_RXN_SCOPE_TANK, 0, &form, expr, 256), SWMM_OK);
    QCOMPARE(form, SWMM_RXN_FORM_NONE);
    QVERIFY(table->isRowHidden(1));
    QVERIFY(add->isEnabled());
    QCOMPARE(swmm_reaction_expr_get(e, SWMM_RXN_SCOPE_PIPE, 0, &form, expr, 256), SWMM_OK);
    QCOMPARE(form, SWMM_RXN_FORM_RATE);
    swmm_engine_destroy(e);
}

/**
 * @brief Require groundwater rows added, edited and removed in the table to reach the engine,
 * with a row that has no expression yet kept in the table only.
 */
void TestReactionSystemEditor::groundwaterLawsReachEngine()
{
    SWMM_Engine e = makeEngine();
    QCOMPARE(swmm_reaction_species_add(e, "A", 0, "MG", 0, 0), SWMM_OK);
    QCOMPARE(swmm_reaction_species_add(e, "B", 0, "MG", 0, 0), SWMM_OK);
    ReactionSystemEditorDialog dlg(e, nullptr);
    child<QPushButton>(dlg, "rx_scopeGroundwater")->click();
    auto *table = child<QTableWidget>(dlg, "rx_groundwaterTable");
    auto *add = child<QPushButton>(dlg, "rx_addExpression");
    QVERIFY(!add->menu());

    add->click();
    QCOMPARE(table->rowCount(), 1);
    QCOMPARE(groundwaterRows(e), QStringList());
    QVERIFY(!dlg.wroteAnyChanges());
    table->item(0, 4)->setText(QStringLiteral("-0.1*A"));
    QCOMPARE(groundwaterRows(e), QStringList{QStringLiteral("* UNSAT A RATE -0.1*A")});
    QVERIFY(dlg.wroteAnyChanges());

    table->item(0, 2)->setText(QStringLiteral("Saturated"));
    table->item(0, 1)->setText(QStringLiteral("Cell 4"));
    QCOMPARE(groundwaterRows(e), QStringList{QStringLiteral("CELL 4 SAT A RATE -0.1*A")});

    add->click();
    table->item(1, 0)->setText(QStringLiteral("B"));
    table->item(1, 2)->setText(QStringLiteral("Soil layer 2"));
    QCOMPARE(groundwaterRows(e).size(), 1);
    table->item(1, 4)->setText(QStringLiteral("0.1*A*GW_SE"));
    QCOMPARE(groundwaterRows(e), (QStringList{QStringLiteral("CELL 4 SAT A RATE -0.1*A"),
                                              QStringLiteral("* LAYER 2 B RATE 0.1*A*GW_SE")}));

    // The pipe and tank laws of the same species are not touched.
    int form = -1;
    char expr[256] = {};
    QCOMPARE(swmm_reaction_expr_get(e, SWMM_RXN_SCOPE_PIPE, 0, &form, expr, 256), SWMM_OK);
    QCOMPARE(form, SWMM_RXN_FORM_NONE);

    // Another tab's edit keeps them, and so does a reload from the File tab's text.
    auto *tabs = child<QTabWidget>(dlg, "rx_tabs");
    tabs->setCurrentIndex(tabs->count() - 2);
    QVERIFY(child<QPlainTextEdit>(dlg, "rx_fileEdit")
                ->toPlainText()
                .contains(QStringLiteral("[REACTION_SUBSURFACE]")));
    tabs->setCurrentIndex(4);
    QCOMPARE(table->rowCount(), 2);

    table->selectRow(0);
    child<QPushButton>(dlg, "rx_removeExpressions")->click();
    QCOMPARE(table->rowCount(), 1);
    QCOMPARE(groundwaterRows(e), QStringList{QStringLiteral("* LAYER 2 B RATE 0.1*A*GW_SE")});
    swmm_engine_destroy(e);
}

/**
 * @brief Require the cell editors to offer dissolved species, the mesh's tags and the soil parts.
 */
void TestReactionSystemEditor::groundwaterChoicesFollowTheModel()
{
    const QString mesh =
        qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QDir::currentPath() + "/tests/gui/data") +
        "/mini_2d.inp";
    SWMM_Engine e = swmm_engine_create();
    QCOMPARE(swmm_engine_open(e, mesh.toUtf8().constData(), nullptr, nullptr, nullptr), SWMM_OK);
    QCOMPARE(swmm_reaction_species_add(e, "A", 0, "MG", 0, 0), SWMM_OK);
    QCOMPARE(swmm_reaction_species_add(e, "FILM", 1, "MG", 0, 0), SWMM_OK);
    QCOMPARE(swmm_2d_set_triangle_tag(e, 1, "Clay channel"), SWMM_OK);
    ReactionSystemEditorDialog dlg(e, nullptr);
    child<QPushButton>(dlg, "rx_scopeGroundwater")->click();
    child<QPushButton>(dlg, "rx_addExpression")->click();
    auto *table = child<QTableWidget>(dlg, "rx_groundwaterTable");
    const auto choices = [table](int column) {
        const QModelIndex index = table->model()->index(0, column);
        auto *delegate = table->itemDelegateForColumn(column);
        QWidget *editor = delegate->createEditor(table->viewport(), {}, index);
        QStringList names;
        if (auto *combo = qobject_cast<QComboBox *>(editor))
            for (int i = 0; i < combo->count(); ++i)
                names << combo->itemText(i);
        delete editor;
        return names;
    };
    QCOMPARE(choices(0), QStringList{QStringLiteral("A")}); // a wall species cannot react here
    QCOMPARE(choices(1), (QStringList{QStringLiteral("All cells"), QStringLiteral("Clay channel")}));
    QCOMPARE(choices(2), (QStringList{QStringLiteral("Unsaturated"), QStringLiteral("Saturated")}));
    QCOMPARE(choices(3), (QStringList{QStringLiteral("Rate"), QStringLiteral("Equilibrium"),
                                      QStringLiteral("Formula")}));

    table->item(0, 4)->setText(QStringLiteral("-0.1*A"));
    table->item(0, 1)->setText(QStringLiteral("Clay channel"));
    QCOMPARE(groundwaterRows(e),
             QStringList{QStringLiteral("TAG \"Clay channel\" UNSAT A RATE -0.1*A")});

    // A word the column does not know is refused with a message.
    table->item(0, 1)->setText(QStringLiteral("Nowhere"));
    QCOMPARE(table->item(0, 1)->text(), QStringLiteral("Clay channel"));
    QVERIFY(child<QLabel>(dlg, "rx_status")->text().contains(QStringLiteral("Nowhere")));
    swmm_engine_destroy(e);
}

/**
 * @brief Require a law the engine refuses to leave the old system, the old cell and a message.
 */
void TestReactionSystemEditor::refusedGroundwaterLawKeepsTheOldSystem()
{
    SWMM_Engine e = makeEngine();
    char error[512] = {};
    QCOMPARE(swmm_reactions_apply_text(e,
                                       "[REACTION_SPECIES]\nBULK A MG\n"
                                       "[REACTION_SUBSURFACE]\n* UNSAT A RATE -0.3*A\n",
                                       error, sizeof(error)),
             SWMM_OK);
    const QStringList before = groundwaterRows(e);
    ReactionSystemEditorDialog dlg(e, nullptr);
    child<QPushButton>(dlg, "rx_scopeGroundwater")->click();
    auto *table = child<QTableWidget>(dlg, "rx_groundwaterTable");
    auto *status = child<QLabel>(dlg, "rx_status");

    // HRT belongs to pipes and tanks.
    table->item(0, 4)->setText(QStringLiteral("-0.3*A*HRT"));
    QVERIFY(!status->text().isEmpty());
    QCOMPARE(table->item(0, 4)->text(), QStringLiteral("-0.3*A"));
    QCOMPARE(groundwaterRows(e), before);
    QVERIFY(!dlg.wroteAnyChanges());

    table->item(0, 4)->setText(QStringLiteral("-0.4*A*GW_THETA"));
    QVERIFY(status->text().isEmpty());
    QCOMPARE(groundwaterRows(e), QStringList{QStringLiteral("* UNSAT A RATE -0.4*A*GW_THETA")});
    swmm_engine_destroy(e);
}

/**
 * @brief Require rows pasted from a spreadsheet to become groundwater laws.
 */
void TestReactionSystemEditor::pastedGroundwaterRowsAreAdded()
{
    SWMM_Engine e = makeEngine();
    QCOMPARE(swmm_reaction_species_add(e, "A", 0, "MG", 0, 0), SWMM_OK);
    ReactionSystemEditorDialog dlg(e, nullptr);
    auto *tabs = child<QTabWidget>(dlg, "rx_tabs");
    tabs->setCurrentIndex(4);
    child<QPushButton>(dlg, "rx_scopeGroundwater")->click();
    auto *table = child<QTableWidget>(dlg, "rx_groundwaterTable");
    dlg.show();
    dlg.activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(&dlg));
    table->setFocus();
    QGuiApplication::clipboard()->setText(
        QStringLiteral("A\tAll cells\tSaturated\tRate\t-0.1*A\n"
                       "A\tCell 2\tUnsaturated\tFormula\t2*DT\n"));
    QTest::keySequence(table, QKeySequence::Paste);
    QCOMPARE(table->rowCount(), 2);
    QCOMPARE(groundwaterRows(e), (QStringList{QStringLiteral("* SAT A RATE -0.1*A"),
                                              QStringLiteral("CELL 2 UNSAT A FORMULA 2*DT")}));
    dlg.hide();
    swmm_engine_destroy(e);
}

/**
 * @brief Require each scope to list exactly the variables its expressions may name.
 */
void TestReactionSystemEditor::variablesAreTheOnesTheEngineAccepts()
{
    SWMM_Engine e = makeEngine();
    QCOMPARE(swmm_reaction_species_add(e, "A", 0, "MG", 0, 0), SWMM_OK);
    ReactionSystemEditorDialog dlg(e, nullptr);
    QVERIFY(variables(dlg).contains(QStringLiteral("HRT")));
    QVERIFY(!variables(dlg).contains(QStringLiteral("GW_THETA")));
    child<QPushButton>(dlg, "rx_scopeGroundwater")->click();
    QCOMPARE(variables(dlg),
             (QStringList{QStringLiteral("DT"), QStringLiteral("GW_DEPTH_M"),
                          QStringLiteral("GW_POROSITY"), QStringLiteral("GW_SE"),
                          QStringLiteral("GW_THETA"), QStringLiteral("TEMP")}));
    swmm_engine_destroy(e);
}

/**
 * @brief Require Save to File as the one primary button without taking Enter, which adds the name
 * being typed instead.
 */
void TestReactionSystemEditor::saveIsPrimaryAndEnterAddsTheTypedName()
{
    SWMM_Engine e = makeEngine();
    ReactionSystemEditorDialog dlg(e, nullptr);
    for (const auto *button : dlg.findChildren<QPushButton *>()) {
        QCOMPARE(button->property("chromePrimary").toBool(),
                 button->objectName() == QLatin1String("rx_saveBtn"));
        QVERIFY(!button->autoDefault() && !button->isDefault());
    }
    auto *name = child<QLineEdit>(dlg, "rx_newSpeciesName");
    name->setText(QStringLiteral("HOCL"));
    QTest::keyClick(name, Qt::Key_Return);
    QCOMPARE(swmm_reaction_species_count(e), 1);
    swmm_engine_destroy(e);
}

QTEST_MAIN(TestReactionSystemEditor)
#include "test_reactionsystemeditor.moc"
