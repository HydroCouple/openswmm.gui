/**
 * @file      test_apply_patch_dialog.cpp
 * @brief     History › Apply patch… (screen 04) and History › Export patch…, on a real check.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * The patch and the project come from patch_fixture.h (one conflict, J4). The test drives the
 * dialog as a person would: the mode buttons, the conflict card's answers and the typed value,
 * and checks what the dialog then says and allows. Light and dark captures and the saved report
 * go to tests/output/scenario_dialogs for the conformance review.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "patch_fixture.h"

#include "dialog_a11y_checks.h"
#include "history/engineobjectdescriber.h"
#include "history/patchapplymodel.h"
#include "ui/dialogs/applypatchdialog.h"
#include "ui/dialogs/exportpatchdialog.h"
#include "ui/theme/thememanager.h"
#include "ui/widgets/patchpreviewview.h"

#include <QComboBox>
#include <QDir>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QPushButton>
#include <QRadioButton>
#include <QTest>

using namespace openswmmvis::history;
using openswmmvis::ui::ApplyPatchDialog;
using openswmmvis::ui::ExportPatchDialog;
using openswmmvis::ui::ThemeManager;

namespace
{

const QString kOutput = QStringLiteral(SCENARIO_TEST_OUTPUT);
const QString kDialogs = QStringLiteral(SCENARIO_DIALOG_OUTPUT);

template <typename T> T *child(QWidget &parent, const char *name)
{
    T *w = parent.findChild<T *>(QLatin1String(name));
    if (!w)
        qFatal("no child %s", name);
    return w;
}

} // namespace

class TestApplyPatchDialog : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();
    void showsThePatchAndItsTarget();
    void answeringTheConflictAllowsApply();
    void typedValueAnswersInDisplayUnits();
    void strictAndForce();
    void threeWayShowsTheMergeAndKeepsItsAnswers();
    void threeWayMergesWhatStrictRefuses();
    void threeWayIsRefusedWithoutTheFromRevision();
    void originAndReport();
    void accessibilityAndCapture();
    void previewDrawsTheNetworkInTheDesignsColors();
    void exportDialogOffersTheStates();

private:
    /// A model of the patch checked against Alt B, owned by @p parent; with @p threeWay, the
    /// three-way check too.
    PatchApplyModel *checkedModel(QObject *parent, bool threeWay = false);

    QString mProject;
    QString mPatch;
    State mState;
    PatchInfo mInfo;
    PatchReport mReport;
    PatchReport mThreeWay;
    SWMM_Engine mEngine = nullptr;
};

void TestApplyPatchDialog::initTestCase()
{
    ThemeManager::instance()->setMode(ThemeManager::Mode::Light);
    const patch_fixture::Fixture f = patch_fixture::build(kOutput + QStringLiteral("/project"),
                                                          QStringLiteral(SCENARIO_TEST_MODEL));
    QVERIFY2(f.ok(), qPrintable(f.error));
    mProject = f.project;
    mPatch = f.patch;
    mState = engine::readState(mProject);
    QVERIFY(mState.ok());
    QVERIFY(engine::inspectPatch(mPatch, &mInfo).ok());
    QVERIFY(engine::checkPatch(mProject, mPatch, SWMM_SCN_APPLY_STRICT, {}, &mReport).ok());
    // The project's history holds the patch's from revision (R1), so three-way can check it.
    const Result threeWay =
        engine::checkPatch(mProject, mPatch, SWMM_SCN_APPLY_THREE_WAY, {}, &mThreeWay);
    QVERIFY2(threeWay.ok(), qPrintable(threeWay.error));

    // The open model the dialog's describer and preview read: a copy of Alt B.
    const QString dir = kOutput + QStringLiteral("/open");
    QDir(dir).removeRecursively();
    QVERIFY(QDir().mkpath(dir));
    const QString open = dir + QStringLiteral("/project.gpkg");
    QVERIFY(QFile::copy(mProject, open));
    mEngine = swmm_engine_create();
    QCOMPARE(swmm_engine_open(mEngine, open.toUtf8().constData(),
                              (dir + QStringLiteral("/open.rpt")).toUtf8().constData(), nullptr,
                              scenario_fixture::kGeoPackagePlugin),
             int(SWMM_OK));
}

void TestApplyPatchDialog::cleanupTestCase()
{
    if (mEngine) {
        swmm_engine_close(mEngine);
        swmm_engine_destroy(mEngine);
    }
}

PatchApplyModel *TestApplyPatchDialog::checkedModel(QObject *parent, bool threeWay)
{
    auto *model = new PatchApplyModel(parent);
    SWMM_Engine e = mEngine;
    model->setPatch(mInfo, mReport, scenario_fixture::readText(mPatch), QStringLiteral("Alt B"),
                    engineObjectDescriber([e] { return e; }), engineFlowUnits(e),
                    engineMapUnits(e));
    if (threeWay)
        model->setThreeWay(mThreeWay);
    return model;
}

void TestApplyPatchDialog::showsThePatchAndItsTarget()
{
    QObject owner;
    ApplyPatchDialog dialog(checkedModel(&owner));
    dialog.setPatchFile(QStringLiteral("reroute-j3.swmmpatch"),
                        mState.revisionLabel(mInfo.fromRevision),
                        mState.revisionLabel(mInfo.toRevision));
    dialog.setTarget(QStringLiteral("Alt B: green infrastructure"));
    QCOMPARE(child<QLabel>(dialog, "applyPatchTitle")->text(),
             QStringLiteral("Apply patch: reroute-j3.swmmpatch"));
    QCOMPARE(child<QLabel>(dialog, "applyPatchSubtitle")->text(),
             QStringLiteral("“Reroute J3 into J5 and upsize C7” · Ada Modeler · from project.gpkg, "
                            "R1 to R2 · 7 objects · US units · no CRS"));
    QCOMPARE(child<QLabel>(dialog, "applyPatchTarget")->accessibleName(),
             QStringLiteral("Apply to: Alt B: green infrastructure, working copy"));

    // One conflict: the dialog opens in Interactive, and Apply waits for an answer.
    QVERIFY(child<QPushButton>(dialog, "applyPatchModeInteractive")->isChecked());
    auto *threeWay = child<QPushButton>(dialog, "applyPatchModeThreeWay");
    QVERIFY(!threeWay->isEnabled());
    // Before a three-way check the dialog cannot offer one.
    QCOMPARE(threeWay->toolTip(), QStringLiteral("Needs R1 in the history of Alt B."));
    QCOMPARE(child<QLabel>(dialog, "applyPatchModeHelp")->text(),
             QStringLiteral("Resolve each conflict below, then apply."));
    QCOMPARE(child<QLabel>(dialog, "applyPatchCleanChip")->text(), QStringLiteral("4 clean"));
    QCOMPARE(child<QLabel>(dialog, "applyPatchAlreadyChip")->text(),
             QStringLiteral("2 already applied"));
    QVERIFY(!child<QLabel>(dialog, "applyPatchSkippedChip")->isVisibleTo(&dialog));
    QCOMPARE(child<QLabel>(dialog, "applyPatchConflictChip")->text(), QStringLiteral("1 conflict"));
    QCOMPARE(child<QLabel>(dialog, "applyPatchNote")->text(),
             QStringLiteral("Resolve 1 conflict to continue."));
    QVERIFY(!dialog.applyButton()->isEnabled());

    // The list holds the objects without a conflict; J4 has a card.
    auto *list = child<QListView>(dialog, "applyPatchChanges");
    QCOMPARE(list->model()->rowCount(), 6);
    const QList<QFrame *> cards =
        dialog.findChildren<QFrame *>(QStringLiteral("applyPatchConflict"));
    QCOMPARE(cards.size(), 1);
    QFrame &card = *cards.front();
    QCOMPARE(child<QLabel>(card, "applyPatchExpected")->text(), QStringLiteral("4971.0 ft"));
    QCOMPARE(child<QLabel>(card, "applyPatchTargetValue")->text(), QStringLiteral("4970.0 ft"));
    QCOMPARE(child<QLabel>(card, "applyPatchPatchValue")->text(), QStringLiteral("4970.5 ft"));
    QCOMPARE(child<QRadioButton>(card, "applyPatchKeep")->text(),
             QStringLiteral("&Keep Alt B’s 4970.0 ft"));
    QCOMPARE(child<QRadioButton>(card, "applyPatchTake")->text(),
             QStringLiteral("&Take the patch’s 4970.5 ft"));
    QCOMPARE(child<QLabel>(card, "applyPatchConflictStatus")->text(), QStringLiteral("Conflict"));
    QCOMPARE(
        child<QLabel>(dialog, "applyPatchAfterText")->text(),
        QStringLiteral("The engine loads the result before anything is kept. A new revision on "
                       "Alt B records this patch, its source (project.gpkg, R2) and the "
                       "outcome of each change."));
}

void TestApplyPatchDialog::answeringTheConflictAllowsApply()
{
    QObject owner;
    PatchApplyModel *model = checkedModel(&owner);
    ApplyPatchDialog dialog(model);
    auto &card = *dialog.findChild<QFrame *>(QStringLiteral("applyPatchConflict"));
    child<QRadioButton>(card, "applyPatchKeep")->click();
    QVERIFY(dialog.applyButton()->isEnabled());
    QCOMPARE(child<QLabel>(card, "applyPatchConflictStatus")->text(), QStringLiteral("Resolved"));
    QCOMPARE(child<QLabel>(dialog, "applyPatchConflictChip")->text(),
             QStringLiteral("1 conflict resolved"));
    QCOMPARE(child<QLabel>(dialog, "applyPatchNote")->text(),
             QStringLiteral("All conflicts resolved. 4 changes will be applied, 3 skipped."));
    const QVector<PatchResolution> answers = model->resolutions();
    QCOMPARE(answers.size(), 1);
    QCOMPARE(answers.front().choice, int(SWMM_SCN_KEEP_TARGET));

    child<QRadioButton>(card, "applyPatchTake")->click();
    QCOMPARE(model->resolutions().front().choice, int(SWMM_SCN_TAKE_PATCH));
    QCOMPARE(child<QLabel>(dialog, "applyPatchNote")->text(),
             QStringLiteral("All conflicts resolved. 5 changes will be applied, 2 skipped."));
}

void TestApplyPatchDialog::typedValueAnswersInDisplayUnits()
{
    QObject owner;
    PatchApplyModel *model = checkedModel(&owner);
    ApplyPatchDialog dialog(model);
    auto &card = *dialog.findChild<QFrame *>(QStringLiteral("applyPatchConflict"));
    auto *value = child<QLineEdit>(card, "applyPatchValue");
    // Choosing "Use another value" with no value is no answer yet.
    child<QRadioButton>(card, "applyPatchUseValue")->click();
    QVERIFY(!dialog.applyButton()->isEnabled());
    QTest::keyClicks(value, QStringLiteral("4970.2"));
    QVERIFY(child<QRadioButton>(card, "applyPatchUseValue")->isChecked());
    QVERIFY(dialog.applyButton()->isEnabled());
    const QVector<PatchResolution> answers = model->resolutions();
    QCOMPARE(answers.size(), 1);
    QCOMPARE(answers.front().choice, int(SWMM_SCN_USE_VALUE));
    QCOMPARE(answers.front().value, QStringLiteral("4970.2"));
    // Erasing the value takes the answer back.
    value->selectAll();
    QTest::keyClick(value, Qt::Key_Backspace);
    QVERIFY(value->text().isEmpty());
    QVERIFY(!dialog.applyButton()->isEnabled());
}

void TestApplyPatchDialog::strictAndForce()
{
    QObject owner;
    PatchApplyModel *model = checkedModel(&owner);
    ApplyPatchDialog dialog(model);
    child<QPushButton>(dialog, "applyPatchModeStrict")->click();
    QCOMPARE(model->mode(), PatchApplyModel::Mode::Strict);
    QCOMPARE(child<QLabel>(dialog, "applyPatchModeHelp")->text(),
             QStringLiteral("Stops at any conflict and writes nothing."));
    QCOMPARE(child<QLabel>(dialog, "applyPatchNote")->text(),
             QStringLiteral("Strict mode: J4 conflicts, so nothing would be written."));
    QVERIFY(!dialog.applyButton()->isEnabled());

    child<QPushButton>(dialog, "applyPatchModeForce")->click();
    QCOMPARE(model->mode(), PatchApplyModel::Mode::Force);
    QVERIFY(dialog.applyButton()->isEnabled());
    auto &card = *dialog.findChild<QFrame *>(QStringLiteral("applyPatchConflict"));
    QCOMPARE(child<QLabel>(card, "applyPatchConflictStatus")->text(), QStringLiteral("Resolved"));
    QCOMPARE(child<QLabel>(dialog, "applyPatchNote")->text(),
             QStringLiteral("J4 will take the patch value (4970.5 ft); the report lists the "
                            "overwrite."));

    // An answer switches the mode back to Interactive.
    child<QRadioButton>(card, "applyPatchKeep")->click();
    QVERIFY(child<QPushButton>(dialog, "applyPatchModeInteractive")->isChecked());
}

void TestApplyPatchDialog::threeWayShowsTheMergeAndKeepsItsAnswers()
{
    // Alt B and the patch both changed J4's invert since R1: a three-way conflict too.
    QObject owner;
    PatchApplyModel *model = checkedModel(&owner, true);
    ApplyPatchDialog dialog(model);
    dialog.setPatchFile(QStringLiteral("reroute-j3.swmmpatch"),
                        mState.revisionLabel(mInfo.fromRevision),
                        mState.revisionLabel(mInfo.toRevision));
    dialog.setOrigin(QStringLiteral("node"), QStringLiteral("J4"),
                     QStringLiteral("Alt B changed it in R3."));
    auto *threeWay = child<QPushButton>(dialog, "applyPatchModeThreeWay");
    QVERIFY(threeWay->isEnabled());
    QCOMPARE(threeWay->toolTip(),
             QStringLiteral("Merge the patch against R1, the revision it was made from"));
    child<QRadioButton>(*dialog.findChild<QFrame *>(QStringLiteral("applyPatchConflict")),
                        "applyPatchKeep")
        ->click();
    QCOMPARE(model->resolutions().size(), 1);

    threeWay->click();
    QCOMPARE(model->mode(), PatchApplyModel::Mode::ThreeWay);
    QVERIFY(threeWay->isChecked());
    QCOMPARE(child<QLabel>(dialog, "applyPatchModeHelp")->text(),
             QStringLiteral("Merges with what changed since R1; resolve what both changed."));
    // The three-way check's rows: its own numbering, so the answer given before is gone.
    QCOMPARE(model->report().changes.size(), mThreeWay.changes.size());
    QVERIFY(model->resolutions().isEmpty());
    QVERIFY(!dialog.applyButton()->isEnabled());
    const QList<QFrame *> cards =
        dialog.findChildren<QFrame *>(QStringLiteral("applyPatchConflict"));
    QCOMPARE(cards.size(), 1);
    QFrame &card = *cards.front();
    QCOMPARE(child<QLabel>(card, "applyPatchOrigin")->text(),
             QStringLiteral("Alt B changed it in R3."));
    // R1's value, Alt B's and the patch's.
    QCOMPARE(child<QLabel>(card, "applyPatchExpected")->text(), QStringLiteral("4971.0 ft"));
    QCOMPARE(child<QLabel>(card, "applyPatchTargetValue")->text(), QStringLiteral("4970.0 ft"));
    QCOMPARE(child<QLabel>(card, "applyPatchPatchValue")->text(), QStringLiteral("4970.5 ft"));

    // An answer in Three-way stays in Three-way, and allows the apply.
    child<QRadioButton>(card, "applyPatchTake")->click();
    QCOMPARE(model->mode(), PatchApplyModel::Mode::ThreeWay);
    QVERIFY(threeWay->isChecked());
    QCOMPARE(model->resolutions().size(), 1);
    QCOMPARE(model->resolutions().front().choice, int(SWMM_SCN_TAKE_PATCH));
    QVERIFY(dialog.applyButton()->isEnabled());
    QVERIFY(model->toMarkdown().contains(QStringLiteral("- Mode: Three-way\n")));

    // Back to Interactive: the strict check again, with no answer.
    child<QPushButton>(dialog, "applyPatchModeInteractive")->click();
    QCOMPARE(model->report().changes.size(), mReport.changes.size());
    QVERIFY(model->resolutions().isEmpty());
    QVERIFY(!dialog.applyButton()->isEnabled());
}

void TestApplyPatchDialog::threeWayMergesWhatStrictRefuses()
{
    // Alt B retagged C8 and the patch drops C3's tag: two lines of one section. Strict finds the
    // section changed; three-way merges the lines, and the apply commits a patch revision.
    const patch_fixture::Fixture f = patch_fixture::build(
        kOutput + QStringLiteral("/three_way_tags"), QStringLiteral(SCENARIO_TEST_MODEL),
        {{QStringLiteral("^(Link\\s+C8\\s+)Swale"), QStringLiteral("\\1Gutter")}});
    QVERIFY2(f.ok(), qPrintable(f.error));
    PatchInfo info;
    QVERIFY(engine::inspectPatch(f.patch, &info).ok());
    PatchReport strict, merged;
    QVERIFY(engine::checkPatch(f.project, f.patch, SWMM_SCN_APPLY_STRICT, {}, &strict).ok());
    const Result threeWayCheck =
        engine::checkPatch(f.project, f.patch, SWMM_SCN_APPLY_THREE_WAY, {}, &merged);
    QVERIFY2(threeWayCheck.ok(), qPrintable(threeWayCheck.error));

    QObject owner;
    auto *model = new PatchApplyModel(&owner);
    SWMM_Engine e = mEngine;
    model->setPatch(info, strict, scenario_fixture::readText(f.patch), QStringLiteral("Alt B"),
                    engineObjectDescriber([e] { return e; }), engineFlowUnits(e),
                    engineMapUnits(e));
    model->setThreeWay(merged);
    ApplyPatchDialog dialog(model);
    QCOMPARE(model->conflicts().size(), 1);
    const PatchChange &tags = strict.changes[model->conflicts().front()];
    QCOMPARE(tags.objectKind, QStringLiteral("section"));
    QCOMPARE(child<QLabel>(dialog, "applyPatchNote")->text(),
             QStringLiteral("Resolve 1 conflict to continue."));

    child<QPushButton>(dialog, "applyPatchModeThreeWay")->click();
    QVERIFY(model->conflicts().isEmpty());
    QVERIFY(!child<QLabel>(dialog, "applyPatchConflictChip")->isVisibleTo(&dialog));
    QVERIFY(dialog.findChildren<QFrame *>(QStringLiteral("applyPatchConflict")).isEmpty());
    QVERIFY(dialog.applyButton()->isEnabled());
    bool mergedByLine = false;
    for (const PatchChange &c : model->report().changes)
        mergedByLine =
            mergedByLine || (c.objectKind == tags.objectKind && c.objectId == tags.objectId &&
                             c.reason == QLatin1String("merged by line"));
    QVERIFY(mergedByLine);

    // What the dialog accepts is what SWMMVis applies.
    PatchReport applied;
    const Result r =
        engine::applyPatch(f.project, f.patch, int(model->mode()), model->resolutions(), {},
                           patch_fixture::tester(), &applied);
    QVERIFY2(r.ok(), qPrintable(r.error));
    QVERIFY(applied.applied);
    const State after = engine::readState(f.project);
    const Revision *revision = after.revision(r.value);
    QVERIFY(revision);
    QCOMPARE(revision->kind, QStringLiteral("patch"));
    QCOMPARE(revision->parents.value(0), f.revisions[3]);
}

void TestApplyPatchDialog::threeWayIsRefusedWithoutTheFromRevision()
{
    // A project made from the same model, with a history of its own: no R1 of the patch's.
    scenario_fixture::Builder b(kOutput + QStringLiteral("/three_way_refused"),
                                QStringLiteral(SCENARIO_TEST_MODEL));
    QVERIFY2(b.save(patch_fixture::pinnedDepths()), qPrintable(b.error()));
    QVERIFY2(!b.commit(QStringLiteral("Another history")).isEmpty(), qPrintable(b.error()));
    PatchReport strict, merged;
    QVERIFY(engine::checkPatch(b.project(), mPatch, SWMM_SCN_APPLY_STRICT, {}, &strict).ok());
    const Result refused =
        engine::checkPatch(b.project(), mPatch, SWMM_SCN_APPLY_THREE_WAY, {}, &merged);
    QCOMPARE(refused.code, int(SWMM_SCN_ERR_INVALID));
    QVERIFY2(refused.error.contains(QStringLiteral("three-way needs the patch's from revision")),
             qPrintable(refused.error));

    QObject owner;
    auto *model = new PatchApplyModel(&owner);
    SWMM_Engine e = mEngine;
    model->setPatch(mInfo, strict, scenario_fixture::readText(mPatch), QStringLiteral("Baseline"),
                    engineObjectDescriber([e] { return e; }), engineFlowUnits(e),
                    engineMapUnits(e));
    model->setThreeWayRefused(); // as SWMMVis passes SWMM_SCN_ERR_INVALID
    ApplyPatchDialog dialog(model);
    dialog.setPatchFile(QStringLiteral("reroute-j3.swmmpatch"));
    auto *threeWay = child<QPushButton>(dialog, "applyPatchModeThreeWay");
    QVERIFY(!threeWay->isEnabled());
    QCOMPARE(
        threeWay->toolTip(),
        QStringLiteral("Needs %1 in the history of Baseline.").arg(mInfo.fromRevision.left(7)));
    model->setMode(PatchApplyModel::Mode::ThreeWay);
    QVERIFY(model->mode() != PatchApplyModel::Mode::ThreeWay);

    // Any other failure shows the engine's message.
    model->setThreeWayRefused(QStringLiteral("The project cannot be opened."));
    QCOMPARE(threeWay->toolTip(), QStringLiteral("The project cannot be opened."));
}

void TestApplyPatchDialog::originAndReport()
{
    QObject owner;
    PatchApplyModel *model = checkedModel(&owner);
    ApplyPatchDialog dialog(model);
    auto &card = *dialog.findChild<QFrame *>(QStringLiteral("applyPatchConflict"));
    auto *origin = child<QLabel>(card, "applyPatchOrigin");
    QVERIFY(!origin->isVisibleTo(&dialog));
    dialog.setOrigin(QStringLiteral("node"), QStringLiteral("J4"),
                     QStringLiteral("Alt B changed it in R3 (openswmm.mcp for Ada Modeler: "
                                    "Underdrain tie-in for the S3 bioretention)."));
    QVERIFY(origin->isVisibleTo(&dialog));

    QVERIFY(QDir().mkpath(kDialogs));
    const QString report = kDialogs + QStringLiteral("/apply-patch-report.md");
    QVERIFY(dialog.saveReport(report));
    const QString md = scenario_fixture::readText(report);
    QVERIFY(md.startsWith(QStringLiteral("# Patch check: Reroute J3 into J5 and upsize C7\n")));
    QVERIFY(md.contains(QStringLiteral("| J4 | Invert elevation | 4971.0 ft | 4970.0 ft |")));
}

void TestApplyPatchDialog::accessibilityAndCapture()
{
    for (const auto mode : {ThemeManager::Mode::Light, ThemeManager::Mode::Dark}) {
        ThemeManager::instance()->setMode(mode);
        QObject owner;
        PatchApplyModel *model = checkedModel(&owner);
        ApplyPatchDialog dialog(model);
        dialog.setPatchFile(QStringLiteral("reroute-j3.swmmpatch"),
                            mState.revisionLabel(mInfo.fromRevision),
                            mState.revisionLabel(mInfo.toRevision));
        dialog.setTarget(QStringLiteral("Alt B: green infrastructure"), QColor(0xE3, 0x74, 0x00));
        dialog.setNetwork(engineNetworkSketch(mEngine));
        dialog.setOrigin(QStringLiteral("node"), QStringLiteral("J4"),
                         QStringLiteral("Alt B changed it in R3 (openswmm.mcp for Ada Modeler: "
                                        "Underdrain tie-in for the S3 bioretention)."));
        swmmvis_test::assertDialogA11y(&dialog);
        auto *preview = child<openswmmvis::ui::PatchPreviewView>(dialog, "patchPreview");
        QCOMPARE(preview->accessibleName(), QStringLiteral("Dry run preview"));
        QCOMPARE(preview->accessibleDescription(),
                 QStringLiteral("Dry run preview on Alt B: 4 objects will change, 2 already "
                                "applied, 1 conflict"));
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        QVERIFY(QDir().mkpath(kDialogs));
        const bool light = mode == ThemeManager::Mode::Light;
        QVERIFY(
            dialog.grab().save(kDialogs + (light ? QStringLiteral("/apply-patch-built.png")
                                                 : QStringLiteral("/apply-patch-built-dark.png"))));
        // Resolved, as the second state of screen 04.
        auto &card = *dialog.findChild<QFrame *>(QStringLiteral("applyPatchConflict"));
        QTest::keyClicks(child<QLineEdit>(card, "applyPatchValue"), QStringLiteral("4970.2"));
        QCoreApplication::processEvents(); // the chips and the status take their new widths
        QCOMPARE(child<QLabel>(dialog, "applyPatchConflictChip")->text(),
                 QStringLiteral("1 conflict resolved"));
        QVERIFY(dialog.grab().save(
            kDialogs + (light ? QStringLiteral("/apply-patch-resolved-built.png")
                              : QStringLiteral("/apply-patch-resolved-built-dark.png"))));
    }
    ThemeManager::instance()->setMode(ThemeManager::Mode::Light);
}

void TestApplyPatchDialog::previewDrawsTheNetworkInTheDesignsColors()
{
    // A subcatchment, a link and a node, colored as screen 04 draws them
    // (HydroCouple/openswmm.gui#23).
    openswmmvis::history::NetworkSketch sketch;
    sketch.areas = {
        QPolygonF({QPointF(0, 0), QPointF(100, 0), QPointF(100, 100), QPointF(0, 100)})};
    sketch.lines = {QPolygonF({QPointF(0, 150), QPointF(100, 150)})};
    sketch.points = {QPointF(50, 200)};
    for (const bool dark : {false, true}) {
        ThemeManager::instance()->setMode(dark ? ThemeManager::Mode::Dark
                                               : ThemeManager::Mode::Light);
        openswmmvis::ui::PatchPreviewView view;
        view.setNetwork(sketch);
        view.resize(400, 400);
        QImage image(view.size(), QImage::Format_ARGB32);
        view.render(&image);
        QVERIFY(QDir().mkpath(kDialogs));
        QVERIFY(image.save(kDialogs + (dark ? QStringLiteral("/preview-network-built-dark.png")
                                            : QStringLiteral("/preview-network-built.png"))));
        // A thin edge blends with what it borders, so the outline counts by hue: green, at
        // least a quarter saturated; links and nodes blue.
        const auto hued = [&image](int fromDegrees, int toDegrees) {
            int n = 0;
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x) {
                    const QColor got = image.pixelColor(x, y);
                    const int hue = got.hsvHue();
                    n += hue >= fromDegrees && hue <= toDegrees && got.hsvSaturationF() >= 0.25f;
                }
            return n;
        };
        const auto exactly = [&image](const QColor &want) {
            int n = 0;
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x)
                    n += image.pixelColor(x, y).rgb() == want.rgb();
            return n;
        };
        const QColor link = dark ? QColor(0x8A, 0xB4, 0xF8) : QColor(0x27, 0x47, 0xC9);
        qInfo().noquote() << (dark ? "dark" : "light") << "green" << hued(90, 160) << "blue"
                          << hued(200, 240) << "link color" << exactly(link);
        QVERIFY(hued(90, 160) >= 100);
        QVERIFY(exactly(link) >= 100);
        if (!dark)
            QVERIFY(exactly(QColor(0xD9, 0xEE, 0xD6)) >= 5000);
    }
    ThemeManager::instance()->setMode(ThemeManager::Mode::Light);
}

void TestApplyPatchDialog::exportDialogOffersTheStates()
{
    ExportPatchDialog dialog;
    QCOMPARE(dialog.windowTitle(), QStringLiteral("Export patch"));
    dialog.setState(mState);
    auto *from = child<QComboBox>(dialog, "exportPatchFrom");
    auto *to = child<QComboBox>(dialog, "exportPatchTo");
    // The working copy's base and the working copy come first, as empty refs.
    QCOMPARE(from->itemText(0), QStringLiteral("R3, the working copy's base"));
    QCOMPARE(to->itemText(0), QStringLiteral("Working copy"));
    QCOMPARE(dialog.fromRef(), QString());
    QCOMPARE(dialog.toRef(), QString());
    QVERIFY(dialog.exportButton()->isEnabled());
    QCOMPARE(from->findText(QStringLiteral("Scenario Alt A (R2)")) >= 0, true);
    QCOMPARE(to->findText(QStringLiteral("Scenario Baseline (R1)")) >= 0, true);

    // Two names of one revision make an empty patch.
    to->setCurrentIndex(to->findText(QStringLiteral("Scenario Alt B (R3)")));
    QVERIFY(!dialog.exportButton()->isEnabled());
    QVERIFY(child<QLabel>(dialog, "exportPatchProblem")->isVisibleTo(&dialog));
    from->setCurrentIndex(from->findText(QStringLiteral("Scenario Baseline (R1)")));
    to->setCurrentIndex(to->findText(QStringLiteral("Scenario Alt A (R2)")));
    QVERIFY(dialog.exportButton()->isEnabled());
    QCOMPARE(dialog.fromRef(), QStringLiteral("Baseline"));
    QCOMPARE(dialog.toRef(), QStringLiteral("Alt A"));
    child<QLineEdit>(dialog, "exportPatchTitle")->setText(QStringLiteral("  Reroute J3  "));
    QCOMPARE(dialog.title(), QStringLiteral("Reroute J3"));
    swmmvis_test::assertDialogA11y(&dialog);

    // What the app then does with the choice: the engine writes the patch.
    const QString out = kOutput + QStringLiteral("/exported.swmmpatch");
    QVERIFY(engine::exportPatch(mProject, dialog.fromRef(), dialog.toRef(), dialog.title(),
                                patch_fixture::tester(), out)
                .ok());
    PatchInfo info;
    QVERIFY(engine::inspectPatch(out, &info).ok());
    QCOMPARE(info.title, QStringLiteral("Reroute J3"));
    QCOMPARE(info.blocks, 7);

    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    QVERIFY(QDir().mkpath(kDialogs));
    QVERIFY(dialog.grab().save(kDialogs + QStringLiteral("/export-patch-built.png")));
}

QTEST_MAIN(TestApplyPatchDialog)
#include "test_apply_patch_dialog.moc"
