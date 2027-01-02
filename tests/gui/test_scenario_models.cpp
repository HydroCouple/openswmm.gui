/**
 * @file      test_scenario_models.cpp
 * @brief     The scenario management models and service, read from a project with history.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * The test builds a GeoPackage project from the site drainage model with the engine:
 *
 *   Baseline  R1 Imported ─ R2 Fixed outfall invert (Run A) ─ R3 Calibrated roughness
 *                                                             (milestone "Permit submittal", Run B)
 *   Alt A     from R2: R4 Deepen C4 and C5 ─ R5 Ponding area at J8 (Run C)
 *   Alt B     from R3: R6 Less impervious cover on S3 and S5, by the agent openswmm.mcp
 *
 * and leaves Alt A with a saved working copy that differs from R5 in seven objects: C12 added
 * (J3 to J5), C3 removed with its tag (the TAGS section), C7's diameter and roughness, J4's
 * invert, and J7 moved, which moves C6 too. Everything stays in tests/output/scenario_models for
 * review.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "scenario_fixture.h"

#include "history/changesetmodel.h"
#include "history/engineobjectdescriber.h"
#include "history/revisiongraphmodel.h"
#include "history/scenariohistory.h"
#include "history/scenariolistmodel.h"
#include "history/scenarioservice.h"

#include <QFile>
#include <QSignalSpy>
#include <QtTest>

using namespace openswmmvis::history;
using scenario_fixture::Edit;

namespace
{

const QString kOutput = QStringLiteral(SCENARIO_TEST_OUTPUT);

/// A junction's full depth of 0 in the .inp asks the engine to derive it from the tallest link
/// at the node (offset included) at each load, and a load raises a set depth that a link
/// outgrows. The fixture saves from text at every step, so it pins depths that fit every link it
/// ever gives a node; the compares then show only the edits.
QVector<Edit> pinnedDepths()
{
    const std::pair<const char *, const char *> depths[] = {
        {"J1", "3"}, {"J2", "1"}, {"J3", "2.25"}, {"J4", "4"},  {"J5", "4"},  {"J6", "4"},
        {"J7", "3"}, {"J8", "4"}, {"J9", "3"},    {"J10", "3"}, {"J11", "5"},
    };
    QVector<Edit> edits;
    for (const auto &[node, depth] : depths)
        edits.push_back({QStringLiteral("^(%1\\s+[0-9.]+\\s+)0(\\s)").arg(QLatin1String(node)),
                         QStringLiteral("\\1%1\\2").arg(QLatin1String(depth))});
    return edits;
}

/// The working copy's edits on top of R5.
QVector<Edit> workingCopyEdits()
{
    return {
        // C12 takes J3's flow to J5 in place of C3.
        {QStringLiteral("^(C11\\s+J11\\s+O1[^\\n]*\\n)"),
         QStringLiteral("\\1C12              J3               J5               231.00     "
                        "0.013      0          0          0          0         \n")},
        {QStringLiteral("^(C11\\s+CIRCULAR[^\\n]*\\n)"),
         QStringLiteral("\\1C12              CIRCULAR     1.5              0          0          "
                        "0          1                    \n")},
        {QStringLiteral("^C3\\s+J3\\s+J4[^\\n]*\\n"), QString()},
        {QStringLiteral("^C3\\s+CIRCULAR[^\\n]*\\n"), QString()},
        {QStringLiteral("^Link\\s+C3\\s[^\\n]*\\n"), QString()},
        {QStringLiteral("^(C7\\s+CIRCULAR\\s+)3\\.5(\\s)"), QStringLiteral("\\14.0\\2")},
        {QStringLiteral("^(C7\\s+J6\\s+J8\\s+95\\.00\\s+)0\\.016"), QStringLiteral("\\10.013")},
        {QStringLiteral("^(J4\\s+)4971(\\s)"), QStringLiteral("\\14970.5\\2")},
        {QStringLiteral("^(J7\\s+)831\\.398(\\s+)709\\.035"),
         QStringLiteral("\\1853.598\\2722.435")},
    };
}

/// What the views ask the open model; here, from the working copy's text.
ObjectDescriber describer()
{
    ObjectDescriber d;
    d.typeName = [](const QString &kind, const QString &) {
        if (kind == QLatin1String("link"))
            return QStringLiteral("Conduit");
        if (kind == QLatin1String("node"))
            return QStringLiteral("Junction");
        return QString();
    };
    d.summary = [](const QString &kind, const QString &id) {
        if (kind == QLatin1String("link") && id == QLatin1String("C12"))
            return QStringLiteral("J3 to J5, 1.5 ft circular");
        return QString();
    };
    d.removedSummary = [](const Change &c) {
        return c.objectId == QLatin1String("C3") ? QStringLiteral("J3 to J4, 2.25 ft circular")
                                                 : QString();
    };
    d.position = [](const QString &kind, const QString &id) -> std::optional<QPointF> {
        if (kind == QLatin1String("node") && id == QLatin1String("J7"))
            return QPointF(853.598, 722.435);
        return std::nullopt;
    };
    d.linkShape = [](const QString &) { return QStringLiteral("CIRCULAR"); };
    return d;
}

bool writeFile(const QString &path, const QString &text)
{
    return scenario_fixture::writeText(path, text);
}

} // namespace

class TestScenarioModels : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void stateReadsTheWholeHistory();
    void revisionsTakeTheirScenariosLanes();
    void revisionGraphRows();
    void scenarioCards();
    void aRefreshKeepsTheCards();
    void changeTableRowsAndValues();
    void engineDescriberReadsTheWorkingCopy();
    void patchDigestReadsBlocks();
    void patchDescribesRemovedObjects();
    void changeFiltersAndCounts();
    void changeExports();
    void serviceRefreshCommitAndSwitch_data();
    void serviceRefreshCommitAndSwitch();
    void serviceComparesTwoRefs();
    void serviceUndoesARevision();
    void serviceReadsAnObjectsHistory();
    void serviceRevertsOneObject();
    void serviceJournal();
    void serviceParksAsItsAuthor();
    void serviceFollowsBaseline();
    void serviceNoticesEditsMadeOutside();
    void serviceNeedsAGeoPackage();

private:
    QString mProject;
    QString mR[7]; ///< Revision IDs; R1 is mR[1].
    State mState;
};

void TestScenarioModels::initTestCase()
{
    scenario_fixture::Builder b(kOutput + QStringLiteral("/project"),
                                QStringLiteral(SCENARIO_TEST_MODEL));
    QVERIFY2(b.ok(), qPrintable(b.error()));
    QVERIFY2(b.save(b.outputToProject() + pinnedDepths()), qPrintable(b.error()));
    mR[1] = b.commit(QStringLiteral("Imported site_drainage_model.inp"));
    QVERIFY2(!mR[1].isEmpty(), qPrintable(b.error()));

    QVERIFY2(b.save({{QStringLiteral("^(O1\\s+)4962(\\s)"), QStringLiteral("\\14961.5\\2")}}),
             qPrintable(b.error()));
    mR[2] = b.commit(QStringLiteral("Fixed outfall invert"));
    QVERIFY2(!mR[2].isEmpty(), qPrintable(b.error()));
    QVERIFY2(b.run(), qPrintable(b.error())); // Run A
    const QString textR2 = b.text();

    QVERIFY2(b.save({{QStringLiteral("^(C8\\s+J8\\s+J9\\s+166\\.00\\s+)0\\.05"),
                      QStringLiteral("\\10.045")},
                     {QStringLiteral("^(C9\\s+J9\\s+J10\\s+320\\.00\\s+)0\\.05"),
                      QStringLiteral("\\10.045")}}),
             qPrintable(b.error()));
    mR[3] = b.commit(QStringLiteral("Calibrated roughness\n\nC8 and C9 from the 2025 survey."));
    QVERIFY2(!mR[3].isEmpty(), qPrintable(b.error()));
    QVERIFY2(b.tag(QStringLiteral("Permit submittal"), QStringLiteral("Baseline")),
             qPrintable(b.error()));
    QVERIFY2(b.run(), qPrintable(b.error())); // Run B
    const QString textR3 = b.text();

    QVERIFY2(b.createScenario(QStringLiteral("Alt A"), mR[2], QStringLiteral("upsized trunk")),
             qPrintable(b.error()));
    QVERIFY2(b.switchTo(QStringLiteral("Alt A"), textR2), qPrintable(b.error()));
    QVERIFY2(
        b.save({{QStringLiteral("^(C4\\s+TRAPEZOIDAL\\s+)3(\\s)"), QStringLiteral("\\14\\2")},
                {QStringLiteral("^(C5\\s+TRAPEZOIDAL\\s+)3(\\s)"), QStringLiteral("\\14\\2")}}),
        qPrintable(b.error()));
    mR[4] = b.commit(QStringLiteral("Deepen C4 and C5 to 4 ft"));
    QVERIFY2(!mR[4].isEmpty(), qPrintable(b.error()));
    QVERIFY2(b.save({{QStringLiteral("^(J8\\s+4966\\.5\\s+4\\s+0\\s+0\\s+)0"),
                      QStringLiteral("\\12000")}}),
             qPrintable(b.error()));
    mR[5] = b.commit(QStringLiteral("Ponding area at J8"));
    QVERIFY2(!mR[5].isEmpty(), qPrintable(b.error()));
    QVERIFY2(b.run(), qPrintable(b.error())); // Run C
    const QString textR5 = b.text();

    QVERIFY2(
        b.createScenario(QStringLiteral("Alt B"), mR[3], QStringLiteral("green infrastructure")),
        qPrintable(b.error()));
    QVERIFY2(b.switchTo(QStringLiteral("Alt B"), textR3), qPrintable(b.error()));
    QVERIFY2(b.save({{QStringLiteral("^(S3\\s+RainGage\\s+J3\\s+3\\.74\\s+)39\\.5"),
                      QStringLiteral("\\130.0")},
                     {QStringLiteral("^(S5\\s+RainGage\\s+J10\\s+4\\.79\\s+)87\\.7"),
                      QStringLiteral("\\175.0")}}),
             qPrintable(b.error()));
    mR[6] = b.commit(QStringLiteral("Less impervious cover on S3 and S5"),
                     QStringLiteral("Ada Modeler"), QStringLiteral("openswmm.mcp"));
    QVERIFY2(!mR[6].isEmpty(), qPrintable(b.error()));

    QVERIFY2(b.switchTo(QStringLiteral("Alt A"), textR5), qPrintable(b.error()));
    QVERIFY2(b.save(workingCopyEdits()), qPrintable(b.error()));

    mProject = b.project();
    mState = engine::readState(mProject);
    QVERIFY2(mState.ok(), qPrintable(mState.error));

    // For review: every change the engine reported.
    QStringList lines;
    for (const Change &c : std::as_const(mState.changes))
        lines << QStringLiteral("%1 %2 %3 %4.%5 [%6] -> [%7]%8")
                     .arg(c.change, c.objectKind, c.objectId, c.table, c.column, c.oldValue,
                          c.newValue, c.hasExtent ? QStringLiteral(" extent") : QString());
    QVERIFY(writeFile(kOutput + QStringLiteral("/working_copy_changes.txt"),
                      lines.join(QLatin1Char('\n')) + QLatin1Char('\n')));
}

void TestScenarioModels::stateReadsTheWholeHistory()
{
    QCOMPARE(mState.status.scenario, QStringLiteral("Alt A"));
    QCOMPARE(mState.status.baseRevisionId, mR[5]);
    QVERIFY(mState.status.hasWorkingCopy);
    QVERIFY(mState.status.dirty);
    QCOMPARE(mState.changedObjects(), 7);
    QCOMPARE(mState.status.added, 1);
    QCOMPARE(mState.status.removed, 1);
    QCOMPARE(mState.status.moved, 2);
    QCOMPARE(mState.status.modified, 3);

    QCOMPARE(mState.revisions.size(), 6);
    for (int n = 1; n <= 6; ++n)
        QCOMPARE(mState.revisionLabel(mR[n]), QStringLiteral("R%1").arg(n));
    // Newest first, and never a parent before its child.
    QCOMPARE(mState.revisions.first().id, mR[6]);
    QCOMPARE(mState.revisions.last().id, mR[1]);
    QCOMPARE(mState.revision(mR[4])->parents, QStringList{mR[2]});
    QCOMPARE(mState.revision(mR[6])->parents, QStringList{mR[3]});
    QCOMPARE(mState.revision(mR[6])->agentSession, QStringLiteral("openswmm.mcp"));
    QCOMPARE(mState.revision(mR[3])->milestones, QStringList{QStringLiteral("Permit submittal")});

    int scenarios = 0, milestones = 0;
    for (const ScenarioRef &r : std::as_const(mState.refs))
        (r.isScenario() ? scenarios : milestones)++;
    QCOMPARE(scenarios, 3);
    QCOMPARE(milestones, 1);

    QCOMPARE(mState.runs.size(), 3);
    QCOMPARE(mState.runs[0].label, QStringLiteral("Run A"));
    QCOMPARE(mState.runs[1].label, QStringLiteral("Run B"));
    QCOMPARE(mState.runs[2].label, QStringLiteral("Run C"));
    QCOMPARE(mState.runs[0].revisionId, mR[2]);
    QCOMPARE(mState.runs[1].revisionId, mR[3]);
    QCOMPARE(mState.runs[2].revisionId, mR[5]);
    for (const Run &run : std::as_const(mState.runs)) {
        QVERIFY(run.createdAt.isValid());
        QVERIFY(run.hasContinuity);
    }
    QVERIFY(mState.run(mState.runs[2].id) != nullptr);
}

void TestScenarioModels::revisionsTakeTheirScenariosLanes()
{
    const QVector<ScenarioRef> order = scenariosInLaneOrder(mState);
    QCOMPARE(order.size(), 3);
    QCOMPARE(order[0].name, QStringLiteral("Baseline"));
    QCOMPARE(order[1].name, QStringLiteral("Alt A"));
    QCOMPARE(order[2].name, QStringLiteral("Alt B"));

    int lanes = 0;
    const QHash<QString, int> lane = revisionLanes(mState, &lanes);
    QCOMPARE(lanes, 3);
    QCOMPARE(lane.value(mR[1]), 0);
    QCOMPARE(lane.value(mR[2]), 0);
    QCOMPARE(lane.value(mR[3]), 0);
    QCOMPARE(lane.value(mR[4]), 1);
    QCOMPARE(lane.value(mR[5]), 1);
    QCOMPARE(lane.value(mR[6]), 2);
}

void TestScenarioModels::revisionGraphRows()
{
    RevisionGraphModel model;
    model.setState(mState);
    QCOMPARE(model.rowCount(), 7);
    QCOMPARE(model.laneCount(), 3);

    const QModelIndex wc = model.index(0);
    QVERIFY(wc.data(RevisionGraphModel::WorkingCopyRole).toBool());
    QCOMPARE(wc.data(RevisionGraphModel::TitleRole).toString(),
             QStringLiteral("7 uncommitted changes on Alt A"));
    QCOMPARE(wc.data(RevisionGraphModel::LaneRole).toInt(), 1);
    QCOMPARE(wc.data(RevisionGraphModel::ParentRowsRole).value<QList<int>>(),
             QList<int>{model.rowOf(mR[5])});

    QCOMPARE(model.rowOf(mR[6]), 1);
    QCOMPARE(model.rowOf(mR[1]), 6);
    const QModelIndex r6 = model.index(model.rowOf(mR[6]));
    QCOMPARE(r6.data(RevisionGraphModel::LabelRole).toString(), QStringLiteral("R6"));
    QCOMPARE(r6.data(RevisionGraphModel::TitleRole).toString(),
             QStringLiteral("Less impervious cover on S3 and S5"));
    const QDateTime at6 = mState.revision(mR[6])->createdAt;
    QCOMPARE(r6.data(RevisionGraphModel::SubtitleRole).toString(),
             QStringLiteral("openswmm.mcp for Ada Modeler · ") +
                 RevisionGraphModel::shortDate(at6));
    QVERIFY(r6.data(RevisionGraphModel::HeadRole).toBool());
    QVERIFY(r6.data(RevisionGraphModel::RunIdsRole).toStringList().isEmpty());

    const QModelIndex r5 = model.index(model.rowOf(mR[5]));
    QVERIFY(r5.data(RevisionGraphModel::CurrentBaseRole).toBool());
    QVERIFY(r5.data(RevisionGraphModel::HeadRole).toBool());
    QCOMPARE(r5.data(RevisionGraphModel::RunLabelsRole).toStringList(),
             QStringList{QStringLiteral("Run C")});

    const QModelIndex r4 = model.index(model.rowOf(mR[4]));
    QCOMPARE(r4.data(RevisionGraphModel::ParentRowsRole).value<QList<int>>(),
             QList<int>{model.rowOf(mR[2])});
    QVERIFY(!r4.data(RevisionGraphModel::HeadRole).toBool());

    const QModelIndex r3 = model.index(model.rowOf(mR[3]));
    QCOMPARE(r3.data(RevisionGraphModel::TitleRole).toString(),
             QStringLiteral("Calibrated roughness"));
    QCOMPARE(r3.data(RevisionGraphModel::SubtitleRole).toString(),
             QStringLiteral("Milestone: Permit submittal · ") +
                 RevisionGraphModel::shortDate(mState.revision(mR[3])->createdAt));
    QCOMPARE(r3.data(RevisionGraphModel::RunLabelsRole).toStringList(),
             QStringList{QStringLiteral("Run B")});

    const QModelIndex r2 = model.index(model.rowOf(mR[2]));
    QCOMPARE(r2.data(RevisionGraphModel::RunLabelsRole).toStringList(),
             QStringList{QStringLiteral("Run A")});
    QCOMPARE(r2.data(RevisionGraphModel::SubtitleRole).toString(),
             QStringLiteral("Ada Modeler · ") +
                 RevisionGraphModel::shortDate(mState.revision(mR[2])->createdAt));

    const QModelIndex r1 = model.index(6);
    QVERIFY(r1.data(RevisionGraphModel::ParentRowsRole).value<QList<int>>().isEmpty());
    QCOMPARE(r1.data(RevisionGraphModel::TitleRole).toString(),
             QStringLiteral("Imported site_drainage_model.inp"));

    // A year other than this one is named.
    const QDateTime old(QDate(2019, 3, 4), QTime(12, 0), QTimeZone::UTC);
    QVERIFY(RevisionGraphModel::shortDate(old).contains(QStringLiteral("2019")));
}

void TestScenarioModels::scenarioCards()
{
    ScenarioListModel model;
    model.setState(mState);
    QCOMPARE(model.rowCount(), 3);
    const QModelIndex base = model.index(model.rowOf(QStringLiteral("Baseline")));
    const QModelIndex a = model.index(model.rowOf(QStringLiteral("Alt A")));
    const QModelIndex b = model.index(model.rowOf(QStringLiteral("Alt B")));
    QCOMPARE(base.row(), 0);

    QCOMPARE(base.data(ScenarioListModel::DetailRole).toString(),
             QStringLiteral("Head R3 · milestone Permit submittal"));
    QCOMPARE(a.data(ScenarioListModel::DetailRole).toString(),
             QStringLiteral("Head R5 · 7 uncommitted changes"));
    QCOMPARE(b.data(ScenarioListModel::DetailRole).toString(),
             QStringLiteral("Head R6 · not run yet"));

    QVERIFY(a.data(ScenarioListModel::CurrentRole).toBool());
    QVERIFY(!base.data(ScenarioListModel::CurrentRole).toBool());
    QCOMPARE(base.data(ScenarioListModel::LatestRunLabelRole).toString(), QStringLiteral("Run B"));
    QCOMPARE(a.data(ScenarioListModel::LatestRunLabelRole).toString(), QStringLiteral("Run C"));
    QVERIFY(b.data(ScenarioListModel::LatestRunIdRole).toString().isEmpty());
    QCOMPARE(b.data(ScenarioListModel::LaneRole).toInt(), 2);
    QCOMPARE(a.data(ScenarioListModel::HeadRevisionRole).toString(), mR[5]);
    QCOMPARE(a.data(ScenarioListModel::DescriptionRole).toString(),
             QStringLiteral("upsized trunk"));
    QVERIFY(base.data(ScenarioListModel::DescriptionRole).toString().isEmpty());
}

void TestScenarioModels::aRefreshKeepsTheCards()
{
    // The same scenarios read again (a run kept, a commit, an edit) change the cards in place, so
    // views keep the card they had. A scenario added or removed builds the list again.
    ScenarioListModel model;
    model.setState(mState);
    const QPersistentModelIndex b(model.index(model.rowOf(QStringLiteral("Alt B"))));
    QSignalSpy resets(&model, &QAbstractItemModel::modelReset);
    QSignalSpy changed(&model, &QAbstractItemModel::dataChanged);

    State again = mState;
    again.status.scenario = QStringLiteral("Alt B");
    model.setState(again);
    QCOMPARE(resets.count(), 0);
    QCOMPARE(changed.count(), 1);
    QVERIFY(b.isValid());
    QCOMPARE(b.data(ScenarioListModel::NameRole).toString(), QStringLiteral("Alt B"));
    QVERIFY(b.data(ScenarioListModel::CurrentRole).toBool());

    State fewer = again;
    fewer.refs.removeIf([](const ScenarioRef &r) { return r.name == QLatin1String("Alt B"); });
    model.setState(fewer);
    QCOMPARE(resets.count(), 1);
    QCOMPARE(model.rowCount(), 2);
    QVERIFY(!b.isValid());
}

void TestScenarioModels::changeTableRowsAndValues()
{
    ChangeSetModel model;
    model.setDescriber(describer());
    model.setFlowUnits(0);
    model.setMapUnits(QStringLiteral("ft"));
    model.setChanges(mState.changes, QStringLiteral("R5 (base)"), QStringLiteral("Working copy"));
    QCOMPARE(model.rowCount(), 8);
    QCOMPARE(model.headerData(ChangeSetModel::BaseColumn, Qt::Horizontal).toString(),
             QStringLiteral("R5 (base)"));
    QCOMPARE(model.headerData(ChangeSetModel::TargetColumn, Qt::Horizontal).toString(),
             QStringLiteral("Working copy"));

    // Added, removed, modified, then moved; within a kind, in the engine's order.
    const auto cell = [&model](int row, int column) {
        return model.index(row, column).data().toString();
    };
    QStringList rows;
    for (int r = 0; r < model.rowCount(); ++r) {
        QStringList cells;
        for (int c = 0; c < ChangeSetModel::ColumnCount; ++c)
            cells << cell(r, c);
        rows << cells.join(QLatin1Char('|'));
    }
    const QStringList expected = {
        QStringLiteral("Added|C12|Conduit|New object|—|J3 to J5, 1.5 ft circular|"),
        QStringLiteral("Removed|C3|Conduit|Whole object|J3 to J4, 2.25 ft circular|—|"),
        QStringLiteral("Modified|C7|Conduit|Roughness|0.016|0.013|"),
        QStringLiteral("Modified|C7|Conduit|Diameter|3.5|4|ft"),
        QStringLiteral("Modified|J4|Junction|Invert elevation|4971|4970.5|ft"),
        QStringLiteral("Modified|TAGS|Section|Text|—|1 line removed|"),
        QStringLiteral("Moved|C6|Conduit|Geometry|—|—|"),
        QStringLiteral("Moved|J7|Junction|Position (x, y)|831.4, 709.0|853.6, 722.4|ft"),
    };
    QCOMPARE(rows, expected);

    // The commit dialog's list: each object once, with a one-line summary (screen 03).
    QStringList objects;
    for (const ObjectChange &o : model.objectChanges())
        objects << QStringLiteral("%1|%2|%3").arg(changeKindName(o.kind), o.objectId, o.summary);
    objects.sort();
    const QStringList expectedObjects{
        QStringLiteral("Added|C12|Conduit, J3 to J5"),
        QStringLiteral("Modified|C7|Roughness, diameter"),
        QStringLiteral("Modified|J4|Invert elevation"),
        QStringLiteral("Modified|TAGS|Text"),
        QStringLiteral("Moved|C6|Geometry"),
        QStringLiteral("Moved|J7|26 ft east-northeast"),
        QStringLiteral("Removed|C3|Conduit, J3 to J4"),
    };
    QCOMPARE(objects, expectedObjects);

    QCOMPARE(model.changesOf(QStringLiteral("link"), QStringLiteral("C7")).size(), 2);
    QSignalSpy selected(&model, &ChangeSetModel::selectedObjectChanged);
    model.setSelectedObject(QStringLiteral("link"), QStringLiteral("C7"));
    QCOMPARE(selected.count(), 1);
    QVERIFY(model.index(2, 0).data(ChangeSetModel::SelectedRole).toBool());
    QVERIFY(model.index(3, 0).data(ChangeSetModel::SelectedRole).toBool());
    QVERIFY(!model.index(4, 0).data(ChangeSetModel::SelectedRole).toBool());

    // Whole-object changes carry an extent for the map.
    QVERIFY(model.index(1, 0).data(ChangeSetModel::HasExtentRole).toBool());
    QVERIFY(model.index(7, 0).data(ChangeSetModel::HasExtentRole).toBool());

    // SI flow units show lengths in meters; cross-section sizes are stored in display units.
    model.setFlowUnits(3);
    QCOMPARE(cell(4, ChangeSetModel::UnitsColumn), QStringLiteral("m"));
    QCOMPARE(cell(4, ChangeSetModel::BaseColumn), QString::number(4971 * 0.3048, 'g', 10));
    QCOMPARE(cell(3, ChangeSetModel::BaseColumn), QStringLiteral("3.5"));
}

void TestScenarioModels::patchDigestReadsBlocks()
{
    // The plan's sample patch, with a removed conduit and a rename added, and the "# at" line a
    // patch since engine E19 carries for matching by location.
    const QString text = QStringLiteral(
        "SWMMPATCH 1\n"
        "patch-id:  bf05\n"
        "title:     Upsize trunk sewer J12 to OF1\n"
        "changes:   5\n"
        "\n"
        "@ link C14 modify\n"
        "  links.xsect_geom1    4 -> 6\n"
        "  conduits.roughness   0.013 -> 0.012\n"
        "# Bulk edit: upsize trunk (SWMMVis journal)\n"
        "# at LINESTRING (822.772 819.444, 915.93 840.146)\n"
        "\n"
        "@ node J12A add\n"
        "  nodes  node_type=JUNCTION invert_elev=101.2 max_depth=12 init_depth=0\n"
        "  geom   POINT (6431205.2 1843310.7)\n"
        "\n"
        "@ link C3 remove\n"
        "  links       link_type=CONDUIT from_node=\"J 3\" to_node=J4 xsect_shape=CIRCULAR "
        "xsect_geom1=2.25 tag=null\n"
        "  geom        LINESTRING (10 20, 15 25, 30 40)\n"
        "  conduits    roughness=0.013 length=231.0\n"
        "# Deleted after C12 took over\n"
        "\n"
        "@ node J9 rename J9A\n"
        "  nodes.id    J9 -> J9A\n"
        "\n"
        "@ node J7 move\n"
        "  nodes.geom           POINT (831.398 709.035) -> POINT (853.598 722.435)\n");
    const PatchDigest digest = PatchDigest::read(text);
    const PatchObject *c14 = digest.find(QStringLiteral("link"), QStringLiteral("C14"));
    QVERIFY(c14);
    QCOMPARE(c14->change, QStringLiteral("modify"));
    QVERIFY(c14->rows.isEmpty()); // changed values are not whole rows
    QCOMPARE(c14->notes, QStringList{QStringLiteral("Bulk edit: upsize trunk (SWMMVis journal)")});
    // A location, not a journal entry.
    QCOMPARE(c14->at, QStringLiteral("LINESTRING (822.772 819.444, 915.93 840.146)"));

    const PatchObject *j12a = digest.find(QStringLiteral("node"), QStringLiteral("J12A"));
    QVERIFY(j12a);
    QCOMPARE(j12a->value(QStringLiteral("nodes"), QStringLiteral("invert_elev")),
             QStringLiteral("101.2"));
    QCOMPARE(wktVertices(j12a->geometry), QPolygonF({QPointF(6431205.2, 1843310.7)}));

    const PatchObject *c3 = digest.find(QStringLiteral("link"), QStringLiteral("C3"));
    QVERIFY(c3);
    QCOMPARE(c3->change, QStringLiteral("remove"));
    QCOMPARE(c3->value(QStringLiteral("links"), QStringLiteral("from_node")),
             QStringLiteral("J 3")); // quoted text keeps its space
    QCOMPARE(c3->value(QStringLiteral("conduits"), QStringLiteral("length")),
             QStringLiteral("231.0"));
    QCOMPARE(wktVertices(c3->geometry),
             QPolygonF({QPointF(10, 20), QPointF(15, 25), QPointF(30, 40)}));
    QCOMPARE(c3->notes, QStringList{QStringLiteral("Deleted after C12 took over")});

    const PatchObject *j7 = digest.find(QStringLiteral("node"), QStringLiteral("J7"));
    QVERIFY(j7);
    QCOMPARE(wktVertices(j7->oldGeometry), QPolygonF({QPointF(831.398, 709.035)}));
    QCOMPARE(wktVertices(j7->newGeometry), QPolygonF({QPointF(853.598, 722.435)}));
    QVERIFY(j7->rows.isEmpty());

    QVERIFY(digest.find(QStringLiteral("node"), QStringLiteral("J9A"))); // filed under the new ID
    QVERIFY(!digest.find(QStringLiteral("node"), QStringLiteral("J9")));

    QCOMPARE(
        wktVertices(QStringLiteral("POLYGON ((0 0, 1 0, 1 1, 0 0), (0.2 0.2, 0.3 0.3))")).size(),
        4);
    QCOMPARE(wktVertices(QStringLiteral("MULTILINESTRING ((0 0, 1 1), (2 2, 3 3))")).size(), 2);
    QVERIFY(wktVertices(QStringLiteral("GEOMETRYCOLLECTION EMPTY")).isEmpty());
}

void TestScenarioModels::patchDescribesRemovedObjects()
{
    // The engine's patch from R5 to the working copy, kept for review.
    QVERIFY(!mState.patch.isEmpty());
    QVERIFY(writeFile(kOutput + QStringLiteral("/working_copy.swmmpatch"), mState.patch));

    // A describer that knows only the working copy, as the engine's does: the removed conduit's
    // type and ends come from the patch.
    ObjectDescriber live = describer();
    live.typeName = {};
    live.removedSummary = {};
    ChangeSetModel model;
    model.setDescriber(live);
    model.setChanges(mState.changes, QStringLiteral("R5 (base)"), QStringLiteral("Working copy"),
                     mState.patch);
    QCOMPARE(model.index(1, ChangeSetModel::ObjectColumn).data().toString(), QStringLiteral("C3"));
    QCOMPARE(model.index(1, ChangeSetModel::KindColumn).data().toString(),
             QStringLiteral("Conduit"));
    QCOMPARE(model.index(1, ChangeSetModel::BaseColumn).data().toString(),
             QStringLiteral("J3 to J4, 2.25 ft circular"));
    const PatchObject *c3 = model.patchObject(QStringLiteral("link"), QStringLiteral("C3"));
    QVERIFY(c3);
    QCOMPARE(wktVertices(c3->geometry).size(), 2); // its ghost on the map
    // Without the patch it is only a link.
    model.setChanges(mState.changes, {}, {});
    QCOMPARE(model.index(1, ChangeSetModel::KindColumn).data().toString(), QStringLiteral("Link"));
    QCOMPARE(model.index(1, ChangeSetModel::BaseColumn).data().toString(), QStringLiteral("—"));
}

void TestScenarioModels::engineDescriberReadsTheWorkingCopy()
{
    const QString dir = kOutput + QStringLiteral("/describer");
    QDir(dir).removeRecursively();
    QVERIFY(QDir().mkpath(dir));
    const QString project = dir + QStringLiteral("/project.gpkg");
    QVERIFY(QFile::copy(mProject, project));
    SWMM_Engine e = swmm_engine_create();
    const QByteArray rpt = (dir + QStringLiteral("/describer.rpt")).toUtf8();
    QCOMPARE(swmm_engine_open(e, project.toUtf8().constData(), rpt.constData(), nullptr,
                              scenario_fixture::kGeoPackagePlugin),
             int(SWMM_OK));
    const ObjectDescriber d = engineObjectDescriber([e] { return e; });
    QCOMPARE(d.typeName(QStringLiteral("link"), QStringLiteral("C12")), QStringLiteral("Conduit"));
    QCOMPARE(d.typeName(QStringLiteral("node"), QStringLiteral("J4")), QStringLiteral("Junction"));
    QCOMPARE(d.typeName(QStringLiteral("node"), QStringLiteral("O1")), QStringLiteral("Outfall"));
    QCOMPARE(d.typeName(QStringLiteral("link"), QStringLiteral("C3")), QString()); // removed
    QCOMPARE(d.summary(QStringLiteral("link"), QStringLiteral("C12")),
             QStringLiteral("J3 to J5, 1.5 ft circular"));
    QCOMPARE(d.linkShape(QStringLiteral("C7")), QStringLiteral("CIRCULAR"));
    const std::optional<QPointF> j7 = d.position(QStringLiteral("node"), QStringLiteral("J7"));
    QVERIFY(j7);
    QVERIFY(qAbs(j7->x() - 853.598) < 1e-6 && qAbs(j7->y() - 722.435) < 1e-6);
    QCOMPARE(engineFlowUnits(e), 0); // CFS
    // Connected objects (HydroCouple/openswmm.gui#23): the object's nodes, the links with an end
    // at one of them and the subcatchments draining to one of them.
    const auto connected = [&d](const QString &kind, const QString &id) {
        QStringList out;
        for (const auto &[k, i] : d.connected(kind, id))
            out << k + QLatin1Char(' ') + i;
        out.sort();
        return out;
    };
    QCOMPARE(connected(QStringLiteral("link"), QStringLiteral("C6")),
             QStringList({QStringLiteral("link C5"), QStringLiteral("link C7"),
                          QStringLiteral("node J6"), QStringLiteral("node J7"),
                          QStringLiteral("subcatchment S4")}));
    QCOMPARE(connected(QStringLiteral("node"), QStringLiteral("J10")),
             QStringList({QStringLiteral("link C10"), QStringLiteral("link C9"),
                          QStringLiteral("subcatchment S5"), QStringLiteral("subcatchment S7")}));
    QCOMPARE(connected(QStringLiteral("subcatchment"), QStringLiteral("S4")),
             QStringList({QStringLiteral("link C6"), QStringLiteral("node J7")}));
    QCOMPARE(connected(QStringLiteral("link"), QStringLiteral("C3")), QStringList()); // removed

    // The commit dialog's list, built as SWMMVis builds it.
    ChangeSetModel model;
    model.setDescriber(d);
    model.setMapUnits(QStringLiteral("ft"));
    model.setChanges(mState.changes, QStringLiteral("R5 (base)"), QStringLiteral("Working copy"));
    QStringList objects;
    for (const ObjectChange &o : model.objectChanges())
        if (o.kind == ChangeKind::Added || o.kind == ChangeKind::Moved)
            objects << QStringLiteral("%1|%2").arg(o.objectId, o.summary);
    objects.sort();
    QCOMPARE(objects,
             QStringList({QStringLiteral("C12|Conduit, J3 to J5"), QStringLiteral("C6|Geometry"),
                          QStringLiteral("J7|26 ft east-northeast")}));
    swmm_engine_close(e);
    swmm_engine_destroy(e);
}

void TestScenarioModels::changeFiltersAndCounts()
{
    ChangeSetModel model;
    model.setChanges(mState.changes, QStringLiteral("R5 (base)"), QStringLiteral("Working copy"));
    QCOMPARE(model.objectCount(ChangeKind::Added), 1);
    QCOMPARE(model.objectCount(ChangeKind::Removed), 1);
    QCOMPARE(model.objectCount(ChangeKind::Modified), 3);
    QCOMPARE(model.objectCount(ChangeKind::Moved), 2);

    QSignalSpy filters(&model, &ChangeSetModel::filtersChanged);
    model.setKindVisible(ChangeKind::Modified, false);
    QCOMPARE(filters.count(), 1);
    QCOMPARE(model.rowCount(), 4);
    QCOMPARE(model.objectCount(ChangeKind::Modified), 3); // the chips count hidden kinds too
    for (const Change &c : model.visibleChanges())
        QVERIFY(changeKindOf(c) != ChangeKind::Modified);
    model.setKindVisible(ChangeKind::Added, false);
    model.setKindVisible(ChangeKind::Removed, false);
    model.setKindVisible(ChangeKind::Moved, false);
    QCOMPARE(model.rowCount(), 0);
    model.setKindVisible(ChangeKind::Moved, true);
    QCOMPARE(model.rowCount(), 2);
    QCOMPARE(model.index(1, ChangeSetModel::ObjectColumn).data().toString(), QStringLiteral("J7"));
}

void TestScenarioModels::changeExports()
{
    ChangeSetModel model;
    model.setDescriber(describer());
    model.setMapUnits(QStringLiteral("ft"));
    model.setChanges(mState.changes, QStringLiteral("R5 (base)"), QStringLiteral("Working copy"));

    const QString csv = model.toCsv();
    QVERIFY(writeFile(kOutput + QStringLiteral("/changes.csv"), csv));
    const QStringList csvLines = csv.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    QCOMPARE(csvLines.size(), 9);
    QCOMPARE(csvLines[0], QStringLiteral("Change,Object,Kind,Field,R5 (base),Working copy,Units"));
    QCOMPARE(csvLines[8],
             QStringLiteral(
                 "Moved,J7,Junction,\"Position (x, y)\",\"831.4, 709.0\",\"853.6, 722.4\",ft"));

    const QString md = model.toMarkdown();
    QVERIFY(writeFile(kOutput + QStringLiteral("/changes.md"), md));
    const QStringList mdLines = md.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    QCOMPARE(mdLines.size(), 10);
    QCOMPARE(
        mdLines[0],
        QStringLiteral("| Change | Object | Kind | Field | R5 (base) | Working copy | Units |"));
    QCOMPARE(mdLines[1], QStringLiteral("| --- | --- | --- | --- | --- | --- | --- |"));
    QCOMPARE(mdLines[5], QStringLiteral("| Modified | C7 | Conduit | Diameter | 3.5 | 4 | ft |"));

    // Exports follow the filters.
    model.setKindVisible(ChangeKind::Modified, false);
    QCOMPARE(model.toCsv().split(QLatin1Char('\n'), Qt::SkipEmptyParts).size(), 5);
}

void TestScenarioModels::serviceRefreshCommitAndSwitch_data()
{
    QTest::addColumn<QString>("file");
    QTest::newRow("GeoPackage") << QStringLiteral("project.gpkg");
    QTest::newRow("HDF5") << QStringLiteral("project.h5");
}

void TestScenarioModels::serviceRefreshCommitAndSwitch()
{
    QFETCH(QString, file);
    const QString dir = kOutput + QStringLiteral("/service_") + QFileInfo(file).suffix();
    QDir(dir).removeRecursively();
    QVERIFY(QDir().mkpath(dir));
    const QString project = dir + QLatin1Char('/') + file;
    // The export makes an HDF5 project of the fixture, history and uncommitted changes included.
    const Result copied = openswmmvis::history::engine::exportProject(mProject, project, {});
    QVERIFY2(copied.ok(), qPrintable(copied.error));

    ScenarioService service;
    service.setActor({QStringLiteral("Ada Modeler"), {}, QStringLiteral("test_scenario_models")});
    QSignalSpy changed(&service, &ScenarioService::stateChanged);
    QSignalSpy failed(&service, &ScenarioService::operationFailed);
    QSignalSpy replaced(&service, &ScenarioService::workingCopyReplaced);
    QSignalSpy recorded(&service, &ScenarioService::committed);
    service.setProjectPath(project);
    QVERIFY(service.isAvailable());
    QTRY_VERIFY_WITH_TIMEOUT(changed.count() >= 1, 20000);
    QTRY_VERIFY_WITH_TIMEOUT(!service.isBusy(), 20000);
    QCOMPARE(service.state().status.scenario, QStringLiteral("Alt A"));
    QCOMPARE(service.revisions()->rowCount(), 7);
    QCOMPARE(service.scenarios()->rowCount(), 3);
    QCOMPARE(service.changes()->rowCount(), 8);
    QCOMPARE(service.changes()->baseLabel(), QStringLiteral("R5 (base)"));
    QCOMPARE(service.statusText(), QStringLiteral("Alt A · 7 uncommitted changes · base R5"));

    // Commit: a new head on Alt A, and a clean working copy.
    scenario_fixture::nextSecond();
    Result committed;
    bool done = false;
    service.commit(QStringLiteral("Reroute J3 to J5"), [&](const Result &r) {
        committed = r;
        done = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(done, 20000);
    QVERIFY2(committed.ok(), qPrintable(committed.error));
    QTRY_VERIFY_WITH_TIMEOUT(!service.isBusy(), 20000);
    QCOMPARE(failed.count(), 0);
    QVERIFY(!service.state().status.dirty);
    QCOMPARE(service.state().status.baseRevisionId, committed.value);
    QCOMPARE(service.state().revisionLabel(committed.value), QStringLiteral("R7"));
    QCOMPARE(recorded.count(), 1);
    QCOMPARE(recorded.first().first().toString(), committed.value);
    QCOMPARE(service.revisions()->rowCount(), 7);
    QCOMPARE(service.revisions()->index(0).data(RevisionGraphModel::LabelRole).toString(),
             QStringLiteral("R7"));
    QCOMPARE(service.changes()->rowCount(), 0);
    QCOMPARE(service.statusText(), QStringLiteral("Alt A · base R7"));
    QCOMPARE(replaced.count(), 0);

    // Switch: the working copy is replaced and the views follow.
    done = false;
    Result switched;
    service.switchTo(QStringLiteral("Baseline"), SWMM_SCN_REFUSE, [&](const Result &r) {
        switched = r;
        done = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(done, 20000);
    QVERIFY2(switched.ok(), qPrintable(switched.error));
    QCOMPARE(replaced.count(), 1);
    QTRY_VERIFY_WITH_TIMEOUT(!service.isBusy(), 20000);
    QCOMPARE(service.state().status.scenario, QStringLiteral("Baseline"));
    QCOMPARE(service.state().status.baseRevisionId, mR[3]);
    QCOMPARE(service.statusText(), QStringLiteral("Baseline · base R3"));
    const QModelIndex base =
        service.scenarios()->index(service.scenarios()->rowOf(QStringLiteral("Baseline")));
    QVERIFY(base.data(ScenarioListModel::CurrentRole).toBool());

    // A failure is reported, not thrown: Alt A cannot be created twice.
    done = false;
    service.createScenario(QStringLiteral("Alt A"), QStringLiteral("Baseline"), {},
                           [&](const Result &) { done = true; });
    QTRY_VERIFY_WITH_TIMEOUT(done, 20000);
    QCOMPARE(failed.count(), 1);
    QVERIFY(!failed.first().at(1).toString().isEmpty());
}

void TestScenarioModels::serviceComparesTwoRefs()
{
    ScenarioService service;
    QSignalSpy changed(&service, &ScenarioService::stateChanged);
    service.setProjectPath(mProject);
    QTRY_VERIFY_WITH_TIMEOUT(changed.count() >= 1, 20000);

    bool done = false;
    service.compare(QStringLiteral("Permit submittal"), QStringLiteral("Alt B"),
                    [&](const Result &) { done = true; });
    QTRY_VERIFY_WITH_TIMEOUT(done, 20000);
    ChangeSetModel *changes = service.changes();
    QCOMPARE(changes->baseLabel(), QStringLiteral("Permit submittal"));
    QCOMPARE(changes->targetLabel(), QStringLiteral("Alt B"));
    QCOMPARE(changes->rowCount(), 2);
    for (const Change &c : changes->visibleChanges()) {
        QCOMPARE(c.objectKind, QStringLiteral("subcatchment"));
        QCOMPARE(c.change, QStringLiteral("modified"));
    }

    // A revision ID is labeled by its number.
    done = false;
    service.compare(mR[1], mR[2], [&](const Result &) { done = true; });
    QTRY_VERIFY_WITH_TIMEOUT(done, 20000);
    QCOMPARE(changes->baseLabel(), QStringLiteral("R1"));
    QCOMPARE(changes->targetLabel(), QStringLiteral("R2"));
    QCOMPARE(changes->rowCount(), 1);
    QCOMPARE(changes->visibleChanges().first().objectId, QStringLiteral("O1"));
}

void TestScenarioModels::serviceUndoesARevision()
{
    const QString dir = kOutput + QStringLiteral("/undo");
    QDir(dir).removeRecursively();
    QVERIFY(QDir().mkpath(dir));
    const QString project = dir + QStringLiteral("/project.gpkg");
    QVERIFY(QFile::copy(mProject, project));

    ScenarioService service;
    service.setActor({QStringLiteral("Ada Modeler"), {}, QStringLiteral("test_scenario_models")});
    QSignalSpy failed(&service, &ScenarioService::operationFailed);
    QSignalSpy replaced(&service, &ScenarioService::workingCopyReplaced);
    QSignalSpy changed(&service, &ScenarioService::stateChanged);
    service.setProjectPath(project);
    QTRY_VERIFY_WITH_TIMEOUT(changed.count() >= 1, 20000);

    // What undoing R5 takes back, read without touching the changes model, which keeps showing
    // the base against the working copy.
    bool done = false;
    QVector<Change> back;
    service.readChanges(mR[5], mR[4],
                        [&](const Result &r, const QVector<Change> &c, const QString &) {
                            QVERIFY(r.ok());
                            back = c;
                            done = true;
                        });
    QTRY_VERIFY_WITH_TIMEOUT(done, 20000);
    QCOMPARE(back.size(), 1);
    QCOMPARE(back.first().objectId, QStringLiteral("J8"));
    QCOMPARE(service.changes()->targetLabel(), QStringLiteral("Working copy"));

    // Uncommitted changes refuse the undo.
    Result result;
    done = false;
    service.revert(mR[5], {}, [&](const Result &r) {
        result = r;
        done = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(done, 20000);
    QCOMPARE(result.code, SWMM_SCN_ERR_DIRTY);
    QCOMPARE(failed.count(), 1);
    QCOMPARE(replaced.count(), 0);

    // Drop the changes: a switch at the base revision would keep them.
    done = false;
    service.switchTo(mR[4], SWMM_SCN_DISCARD, {});
    service.switchTo(QStringLiteral("Alt A"), SWMM_SCN_REFUSE, [&](const Result &r) {
        QVERIFY(r.ok());
        done = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(done, 20000);
    replaced.clear();
    done = false;
    service.revert(mR[5], {}, [&](const Result &r) {
        result = r;
        done = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(done, 20000);
    QCOMPARE(result.code, SWMM_SCN_OK);
    QCOMPARE(replaced.count(), 1);
    QTRY_COMPARE_WITH_TIMEOUT(service.state().status.baseRevisionId, result.value, 20000);
    const Revision *undo = service.state().revision(result.value);
    QVERIFY(undo);
    QCOMPARE(undo->kind, QStringLiteral("revert"));
    QCOMPARE(undo->message, QStringLiteral("Revert \"Ponding area at J8\""));
    QCOMPARE(undo->parents, QStringList{mR[5]});
    QVERIFY(!service.state().status.dirty);

    // A second undo finds nothing to take back and replaces nothing.
    done = false;
    service.revert(mR[5], {}, [&](const Result &r) {
        result = r;
        done = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(done, 20000);
    QCOMPARE(result.code, SWMM_SCN_NOTHING_TO_COMMIT);
    QCOMPARE(replaced.count(), 1);
}

void TestScenarioModels::serviceReadsAnObjectsHistory()
{
    ScenarioService service;
    QSignalSpy changed(&service, &ScenarioService::stateChanged);
    service.setProjectPath(mProject);
    QTRY_VERIFY_WITH_TIMEOUT(changed.count() >= 1, 20000);
    QTRY_VERIFY_WITH_TIMEOUT(!service.isBusy(), 20000);
    QCOMPARE(service.compareFromRevision(), mR[5]);

    // The first-parent line from R5 is R5, R4, R2, R1.
    const auto history = [&service](const QString &kind, const QString &id,
                                    const QVector<QPair<QString, QString>> &connected = {}) {
        bool done = false;
        QVector<QPair<QString, QString>> out;
        service.objectHistory(
            kind, id, service.compareFromRevision(),
            [&](const QVector<QPair<QString, QString>> &entries) {
                out = entries;
                done = true;
            },
            connected);
        [&done] { QTRY_VERIFY_WITH_TIMEOUT(done, 20000); }();
        return out;
    };
    using Entries = QVector<QPair<QString, QString>>;
    QCOMPARE(history(QStringLiteral("node"), QStringLiteral("J8")),
             (Entries{{mR[5], QStringLiteral("modified")}, {mR[1], QStringLiteral("imported")}}));
    QCOMPARE(history(QStringLiteral("link"), QStringLiteral("C4")),
             (Entries{{mR[4], QStringLiteral("modified")}, {mR[1], QStringLiteral("imported")}}));
    QCOMPARE(history(QStringLiteral("node"), QStringLiteral("O1")),
             (Entries{{mR[2], QStringLiteral("modified")}, {mR[1], QStringLiteral("imported")}}));
    QCOMPARE(history(QStringLiteral("node"), QStringLiteral("J1")),
             (Entries{{mR[1], QStringLiteral("imported")}}));
    // C8 changed on Baseline (R3), which is not on this line.
    QCOMPARE(history(QStringLiteral("link"), QStringLiteral("C8")),
             (Entries{{mR[1], QStringLiteral("imported")}}));
    // R4 left C6 alone but deepened C5, which shares J6 with it (HydroCouple/openswmm.gui#23).
    const Entries c6Neighbors{{QStringLiteral("node"), QStringLiteral("J6")},
                              {QStringLiteral("node"), QStringLiteral("J7")},
                              {QStringLiteral("link"), QStringLiteral("C5")},
                              {QStringLiteral("link"), QStringLiteral("C7")},
                              {QStringLiteral("subcatchment"), QStringLiteral("S4")}};
    QCOMPARE(history(QStringLiteral("link"), QStringLiteral("C6"), c6Neighbors),
             (Entries{{mR[4], QStringLiteral("untouched")}, {mR[1], QStringLiteral("imported")}}));
    // A revision that changed the object itself is never "untouched".
    QCOMPARE(history(QStringLiteral("link"), QStringLiteral("C4"),
                     {{QStringLiteral("link"), QStringLiteral("C5")}}),
             (Entries{{mR[4], QStringLiteral("modified")}, {mR[1], QStringLiteral("imported")}}));
}

void TestScenarioModels::serviceRevertsOneObject()
{
    const QString dir = kOutput + QStringLiteral("/revert_object");
    QDir(dir).removeRecursively();
    QVERIFY(QDir().mkpath(dir));
    const QString project = dir + QStringLiteral("/project.gpkg");
    QVERIFY(QFile::copy(mProject, project));

    ScenarioService service;
    QSignalSpy failed(&service, &ScenarioService::operationFailed);
    QSignalSpy replaced(&service, &ScenarioService::workingCopyReplaced);
    QSignalSpy changed(&service, &ScenarioService::stateChanged);
    service.setProjectPath(project);
    QTRY_VERIFY_WITH_TIMEOUT(changed.count() >= 1, 20000);
    QTRY_VERIFY_WITH_TIMEOUT(!service.isBusy(), 20000);
    const auto objects = [&service] {
        QStringList ids;
        for (const ObjectChange &o : service.changes()->objectChanges())
            ids << o.objectId;
        ids.sort();
        return ids;
    };
    QCOMPARE(objects(),
             (QStringList{QStringLiteral("C12"), QStringLiteral("C3"), QStringLiteral("C6"),
                          QStringLiteral("C7"), QStringLiteral("J4"), QStringLiteral("J7"),
                          QStringLiteral("TAGS")}));

    // A modified, a removed and an added object each go back to R5; nothing else moves.
    const auto revert = [&](const QString &kind, const QString &id) {
        const int before = changed.count();
        Result result;
        bool done = false;
        service.revertObject(kind, id, [&](const Result &r) {
            result = r;
            done = true;
        });
        [&] {
            QTRY_VERIFY_WITH_TIMEOUT(done, 20000);
            QTRY_VERIFY_WITH_TIMEOUT(changed.count() > before, 20000);
        }();
        return result;
    };
    QVERIFY(revert(QStringLiteral("link"), QStringLiteral("C7")).ok());
    QCOMPARE(replaced.count(), 1);
    QVERIFY(!objects().contains(QStringLiteral("C7")));
    QVERIFY(revert(QStringLiteral("link"), QStringLiteral("C3")).ok());
    QVERIFY(!objects().contains(QStringLiteral("C3")));
    QVERIFY(revert(QStringLiteral("link"), QStringLiteral("C12")).ok());
    QCOMPARE(objects(), (QStringList{QStringLiteral("C6"), QStringLiteral("J4"),
                                     QStringLiteral("J7"), QStringLiteral("TAGS")}));
    QCOMPARE(replaced.count(), 3);
    QCOMPARE(failed.count(), 0);
    QVERIFY(service.state().status.dirty);
    // The restored conduit has its R5 values back.
    QVector<Change> c3;
    QVERIFY(engine::compare(project, mR[5], {}, &c3).ok());
    for (const Change &c : c3)
        QVERIFY2(c.objectId != QLatin1String("C3"), qPrintable(c.column));
}

void TestScenarioModels::serviceJournal()
{
    const QString dir = kOutput + QStringLiteral("/journal");
    QDir(dir).removeRecursively();
    QVERIFY(QDir().mkpath(dir));
    const QString project = dir + QStringLiteral("/project.gpkg");
    QVERIFY(QFile::copy(mProject, project));

    ScenarioService service;
    service.setActor({QStringLiteral("Ada Modeler"), {}, QStringLiteral("test_scenario_models")});
    QSignalSpy failed(&service, &ScenarioService::operationFailed);
    service.setProjectPath(project);
    service.journalAppend(QStringLiteral("Move J7"),
                          QStringLiteral("[{\"kind\":\"node\",\"id\":\"J7\"}]"));
    service.journalAppend(QStringLiteral("Change C7's diameter"),
                          QStringLiteral("[{\"kind\":\"link\",\"id\":\"C7\"}]"));
    Result draft;
    bool done = false;
    service.journalDraft([&](const Result &r) {
        draft = r;
        done = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(done, 20000);
    QVERIFY2(draft.ok(), qPrintable(draft.error));
    QCOMPARE(draft.value, QStringLiteral("Move J7; Change C7's diameter"));

    service.journalUndo(QStringLiteral("Change C7's diameter"));
    done = false;
    service.journalDraft([&](const Result &r) {
        draft = r;
        done = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(done, 20000);
    QCOMPARE(draft.value, QStringLiteral("Move J7"));
    QCOMPARE(failed.count(), 0);

    // The entries one by one (HydroCouple/openswmm.gui#23): the undone one is flagged, and the
    // state holds them after a refresh.
    QVector<JournalEntry> entries;
    done = false;
    service.journalEntries([&](const Result &r, const QVector<JournalEntry> &read) {
        QVERIFY2(r.ok(), qPrintable(r.error));
        entries = read;
        done = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(done, 20000);
    QCOMPARE(entries.size(), 2);
    QVERIFY(!entries[0].undone);
    QVERIFY(entries[1].undone);
    QCOMPARE(entries[0].actor, QStringLiteral("Ada Modeler"));
    QVERIFY(entries[0].at.isValid());
    QVERIFY(entries[0].revisionId.isEmpty());
    QCOMPARE(draftEdits(entries), QStringList{QStringLiteral("Move J7")});
    service.refresh();
    QTRY_VERIFY_WITH_TIMEOUT(!service.isBusy() && service.state().journal.size() == 2, 20000);
    const JournalEntry *j7 =
        service.state().journalEntryFor(QStringLiteral("node"), QStringLiteral("J7"));
    QVERIFY(j7);
    QCOMPARE(j7->description, QStringLiteral("Move J7"));
    // An undone entry, or another kind, names nothing.
    QVERIFY(!service.state().journalEntryFor(QStringLiteral("link"), QStringLiteral("C7")));
    QVERIFY(!service.state().journalEntryFor(QStringLiteral("link"), QStringLiteral("J7")));
    // A rename names the object by either ID, as the engine's patch notes do.
    JournalEntry renamed;
    renamed.objectRefs = QStringLiteral(R"([{"kind":"link","id":"C9","renamed_from":"C8"}])");
    QVERIFY(renamed.names(QStringLiteral("link"), QStringLiteral("C9")));
    QVERIFY(renamed.names(QStringLiteral("link"), QStringLiteral("C8")));
    QVERIFY(!renamed.names(QStringLiteral("node"), QStringLiteral("C9")));

    // A commit stamps the entries: undoing past it, or redoing with nothing undone, is a new edit.
    done = false;
    service.commit(QStringLiteral("Move J7"), [&](const Result &r) {
        QVERIFY2(r.ok(), qPrintable(r.error));
        done = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(done, 60000);
    service.journalUndo(QStringLiteral("Move J7"));
    service.journalRedo(QStringLiteral("Move J7"));
    done = false;
    service.journalDraft([&](const Result &r) {
        draft = r;
        done = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(done, 20000);
    QCOMPARE(draft.value, QStringLiteral("Undo Move J7; Move J7"));
    QCOMPARE(failed.count(), 0);

    // Without an author nothing is written.
    service.setActor({});
    service.journalAppend(QStringLiteral("Not recorded"));
    service.journalUndo(QStringLiteral("Not recorded"));
    done = false;
    service.journalDraft([&](const Result &r) {
        draft = r;
        done = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(done, 20000);
    QCOMPARE(draft.value, QStringLiteral("Undo Move J7; Move J7"));
}

void TestScenarioModels::serviceParksAsItsAuthor()
{
    // A park names the service's author, as a commit does, also when the journal's newest entry
    // is someone else's (HydroCouple/openswmm.gui#25).
    const QString dir = kOutput + QStringLiteral("/park");
    QDir(dir).removeRecursively();
    QVERIFY(QDir().mkpath(dir));
    const QString project = dir + QStringLiteral("/project.gpkg");
    QVERIFY(QFile::copy(mProject, project));

    ScenarioService service;
    QSignalSpy failed(&service, &ScenarioService::operationFailed);
    service.setActor({QStringLiteral("Ben Reviewer"), {}, QStringLiteral("test_scenario_models")});
    service.setProjectPath(project);
    service.journalAppend(QStringLiteral("Move J7"),
                          QStringLiteral("[{\"kind\":\"node\",\"id\":\"J7\"}]"));
    service.setActor({QStringLiteral("Ada Modeler"), {}, QStringLiteral("test_scenario_models")});
    QTRY_VERIFY_WITH_TIMEOUT(!service.isBusy(), 20000);
    QVERIFY(service.state().status.dirty);

    Result parked;
    bool done = false;
    service.switchTo(QStringLiteral("Baseline"), SWMM_SCN_PARK, [&](const Result &r) {
        parked = r;
        done = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(done, 20000);
    QVERIFY2(parked.ok(), qPrintable(parked.error));
    QTRY_VERIFY_WITH_TIMEOUT(!service.isBusy(), 20000);
    QCOMPARE(failed.count(), 0);
    QCOMPARE(service.state().status.scenario, QStringLiteral("Baseline"));

    SWMM_Gpkg g = swmm_gpkg_open(project.toUtf8().constData());
    QVERIFY(g);
    char author[64] = "";
    const int found = swmm_gpkg_query_text(
        g, "SELECT author FROM prov_revisions WHERE message = 'Parked changes of Alt A'", author,
        int(sizeof author));
    char actor[64] = "";
    swmm_gpkg_query_text(g,
                         "SELECT j.actor FROM prov_journal j JOIN prov_revisions r ON "
                         "r.revision_id = j.revision_id WHERE r.message LIKE 'Parked%' AND "
                         "j.description = 'Move J7'",
                         actor, int(sizeof actor));
    swmm_gpkg_close(g);
    QVERIFY(found >= 0);
    QCOMPARE(QString::fromUtf8(author), QStringLiteral("Ada Modeler"));
    QCOMPARE(QString::fromUtf8(actor), QStringLiteral("Ben Reviewer"));
}

void TestScenarioModels::serviceFollowsBaseline()
{
    // Alt A changed C4's depth and Alt B C7's roughness; both follow Baseline, which then changes
    // C7's roughness: Alt A moves, Alt B stays with a conflict.
    scenario_fixture::Builder b(kOutput + QStringLiteral("/follow"),
                                QStringLiteral(SCENARIO_TEST_MODEL));
    const QString baseline = QStringLiteral("Baseline"), altA = QStringLiteral("Alt A"),
                  altB = QStringLiteral("Alt B");
    const auto roughness = [](const char *value) {
        return Edit{QStringLiteral("^(C7\\s+J6\\s+J8\\s+95\\.00\\s+)[0-9.]+"),
                    QStringLiteral("\\1%1").arg(QLatin1String(value))};
    };
    QVERIFY2(b.save(pinnedDepths()), qPrintable(b.error()));
    const QString r1 = b.commit(QStringLiteral("Imported"));
    const QString text = b.text();
    QVERIFY2(b.createScenario(altA, r1) && b.switchTo(altA, text), qPrintable(b.error()));
    QVERIFY2(
        b.save({{QStringLiteral("^(C4\\s+TRAPEZOIDAL\\s+)3(\\s)"), QStringLiteral("\\14\\2")}}),
        qPrintable(b.error()));
    const QString a1 = b.commit(QStringLiteral("Deepen C4"));
    QVERIFY2(b.createScenario(altB, r1) && b.switchTo(altB, text), qPrintable(b.error()));
    QVERIFY2(b.save({roughness("0.011")}), qPrintable(b.error()));
    const QString b1 = b.commit(QStringLiteral("Line C7"));
    QVERIFY2(b.switchTo(baseline, text), qPrintable(b.error()));

    ScenarioService service;
    service.setActor({QStringLiteral("Ada Modeler"), {}, QStringLiteral("test_scenario_models")});
    QSignalSpy failed(&service, &ScenarioService::operationFailed);
    QVector<UpdateReport> follows;
    QHash<QString, QString> heads;
    connect(&service, &ScenarioService::followed, this,
            [&](const UpdateReport &report, const QHash<QString, QString> &previous) {
                follows << report;
                heads = previous;
            });
    service.setProjectPath(b.project());
    QTRY_VERIFY_WITH_TIMEOUT(!service.isBusy(), 20000);
    const auto card = [&service](const QString &name, int role) {
        return service.scenarios()->index(service.scenarios()->rowOf(name)).data(role);
    };
    QVERIFY(card(altA, ScenarioListModel::FollowsRole).toString().isEmpty());

    // Setting it moves nothing, and a scenario on Baseline's head is not behind.
    service.setFollow(altA, baseline);
    service.setFollow(altB, baseline);
    QTRY_VERIFY_WITH_TIMEOUT(!service.isBusy(), 20000);
    QCOMPARE(card(altA, ScenarioListModel::FollowsRole).toString(), baseline);
    QVERIFY(!card(altA, ScenarioListModel::BehindRole).toBool());
    QCOMPARE(service.state().scenario(altA)->revisionId, a1);
    QCOMPARE(follows.size(), 0);

    // A scenario cannot follow the one that follows it: the engine says why.
    service.setFollow(baseline, altA);
    QTRY_VERIFY_WITH_TIMEOUT(!service.isBusy(), 20000);
    QCOMPARE(failed.count(), 1);
    QVERIFY(service.state().scenario(baseline)->follows.isEmpty());

    QVERIFY2(b.save({roughness("0.013")}), qPrintable(b.error()));
    scenario_fixture::nextSecond();
    Result committed;
    service.commit(QStringLiteral("Calibrate C7"),
                   [&committed](const Result &r) { committed = r; });
    QTRY_VERIFY_WITH_TIMEOUT(!service.isBusy(), 20000);
    QVERIFY2(committed.ok(), qPrintable(committed.error));
    QCOMPARE(follows.size(), 1);
    QCOMPARE(heads.value(altA), a1);
    QCOMPARE(heads.value(baseline), r1);
    const UpdateReport report = follows.first();
    QCOMPARE(report.scenarios.size(), 2);
    QVERIFY(report.batch.startsWith(QLatin1String("follow:")));
    const State &state = service.state();
    const Revision *moved = state.revision(state.scenario(altA)->revisionId);
    QVERIFY(moved);
    QCOMPARE(moved->parents, QStringList({committed.value}));
    QCOMPARE(moved->rebasedFrom, a1);
    QCOMPARE(state.scenario(altB)->revisionId, b1);
    QVERIFY(!card(altA, ScenarioListModel::BehindRole).toBool());
    QVERIFY(card(altB, ScenarioListModel::BehindRole).toBool());
    QCOMPARE(card(altB, ScenarioListModel::DetailRole).toString(),
             QStringLiteral("Head %1 · did not follow: 1 conflict with %2")
                 .arg(state.revisionLabel(b1), state.revisionLabel(committed.value)));

    // Undo update takes the follower back; it is behind then, with no conflict to name.
    Result undone;
    service.undoUpdate(report.batch, false, [&undone](const Result &r) { undone = r; });
    QTRY_VERIFY_WITH_TIMEOUT(!service.isBusy(), 20000);
    QVERIFY2(undone.ok(), qPrintable(undone.error));
    QCOMPARE(service.state().scenario(altA)->revisionId, a1);
    QCOMPARE(card(altA, ScenarioListModel::DetailRole).toString(),
             QStringLiteral("Head %1 · behind Baseline %2")
                 .arg(service.state().revisionLabel(a1),
                      service.state().revisionLabel(committed.value)));

    // Off: no badge, nothing behind.
    service.setFollow(altB, {});
    QTRY_VERIFY_WITH_TIMEOUT(!service.isBusy(), 20000);
    QVERIFY(card(altB, ScenarioListModel::FollowsRole).toString().isEmpty());
    QVERIFY(!card(altB, ScenarioListModel::BehindRole).toBool());
    QCOMPARE(failed.count(), 1);
}

void TestScenarioModels::serviceNoticesEditsMadeOutside()
{
    scenario_fixture::Builder b(kOutput + QStringLiteral("/outside"),
                                QStringLiteral(SCENARIO_TEST_MODEL));
    QVERIFY2(b.save(pinnedDepths()), qPrintable(b.error()));
    QVERIFY2(!b.commit(QStringLiteral("Imported")).isEmpty(), qPrintable(b.error()));

    ScenarioService service;
    QSignalSpy changed(&service, &ScenarioService::stateChanged);
    QSignalSpy outside(&service, &ScenarioService::changedOutside);
    service.setProjectPath(b.project());
    QTRY_VERIFY_WITH_TIMEOUT(!service.isBusy(), 20000);

    // Nothing changed: the history is not read again.
    const int reads = changed.count();
    service.checkFile();
    QTRY_VERIFY_WITH_TIMEOUT(!service.isBusy(), 20000);
    QCOMPARE(changed.count(), reads);

    // Something else writes the file (the fixture's own engine): the count is live again, and
    // the object is marked.
    const auto depth = [](const char *value) {
        return Edit{QStringLiteral("^(C4\\s+TRAPEZOIDAL\\s+)[0-9.]+(\\s)"),
                    QStringLiteral("\\1%1\\2").arg(QLatin1String(value))};
    };
    QVERIFY2(b.save({depth("4")}), qPrintable(b.error()));
    service.checkFile();
    QTRY_COMPARE_WITH_TIMEOUT(outside.count(), 1, 20000);
    QTRY_VERIFY_WITH_TIMEOUT(!service.isBusy(), 20000);
    QCOMPARE(service.changedOutsideCount(), 1);
    QVERIFY(service.isChangedOutside(QStringLiteral("link"), QStringLiteral("C4")));
    QVERIFY(!service.isChangedOutside(QStringLiteral("link"), QStringLiteral("C5")));
    QCOMPARE(service.statusText(),
             QStringLiteral("Baseline · 1 uncommitted change · base R1 · changed outside SWMMVis"));

    // The same object changed again counts once; put back, nothing is uncommitted.
    QVERIFY2(b.save({depth("5")}), qPrintable(b.error()));
    service.checkFile();
    QTRY_COMPARE_WITH_TIMEOUT(outside.count(), 2, 20000);
    QCOMPARE(service.changedOutsideCount(), 1);

    // A new scenario made outside is read, and is no change of the working copy.
    QVERIFY2(b.createScenario(QStringLiteral("Alt A"), QStringLiteral("Baseline")),
             qPrintable(b.error()));
    service.checkFile();
    QTRY_COMPARE_WITH_TIMEOUT(service.scenarios()->rowCount(), 2, 20000);
    QCOMPARE(outside.count(), 2);

    // A save from this window writes its model over the file.
    service.refreshAfterSave();
    QTRY_VERIFY_WITH_TIMEOUT(!service.isBusy(), 20000);
    QVERIFY(!service.isChangedOutside());
    QCOMPARE(service.changedOutsideCount(), 0);
    QCOMPARE(service.statusText(), QStringLiteral("Baseline · 1 uncommitted change · base R1"));
}

void TestScenarioModels::serviceNeedsAGeoPackage()
{
    ScenarioService service;
    service.setProjectPath(QStringLiteral(SCENARIO_TEST_MODEL));
    QVERIFY(!service.isAvailable());
    QVERIFY(service.unavailableReason().contains(QStringLiteral(".gpkg")));
    QVERIFY(service.unavailableReason().contains(QStringLiteral(".h5")));
    QVERIFY(service.statusText().isEmpty());
    service.setProjectPath(kOutput + QStringLiteral("/not_saved_yet.gpkg"));
    QVERIFY(!service.isAvailable());
    QCOMPARE(service.unavailableReason(), QStringLiteral("Save the project to start its history."));
    QSignalSpy failed(&service, &ScenarioService::operationFailed);
    bool done = false;
    service.commit(QStringLiteral("x"), [&](const Result &r) {
        QVERIFY(!r.ok());
        done = true;
    });
    QVERIFY(done);
    QCOMPARE(failed.count(), 1);
}

QTEST_GUILESS_MAIN(TestScenarioModels)
#include "test_scenario_models.moc"
