/**
 * @file      test_patch_series_model.cpp
 * @brief     A patch series checked against a project that numbers the network its own way
 *            (screen 18, G17/G18), through PatchSeriesModel and the engine.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * The series and the "city" project come from series_fixture.h. The tests check what the engine
 * reports (matches by location, an ambiguous match with its candidates, a far ID match), what
 * the series model makes of it (the strip's outcomes, the Matched text, answers numbered across
 * the series, a stopped series asking for a check), and that a pick written as an ID map lets
 * the series apply. Projects, patches and maps stay in tests/output/patch_series_model.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "series_fixture.h"

#include "history/engineobjectdescriber.h"
#include "history/patchapplymodel.h"
#include "history/patchseriesmodel.h"
#include "history/scenariohistory.h"

#include <QSignalSpy>
#include <QtTest>

using namespace openswmmvis::history;

namespace
{

const QString kOutput = QStringLiteral(SCENARIO_TEST_OUTPUT);

const PatchChange *changeOf(const PatchReport &report, const QString &kind, const QString &id)
{
    for (const PatchChange &c : report.changes)
        if (c.objectKind == kind && c.objectId == id)
            return &c;
    return nullptr;
}

} // namespace

class TestPatchSeriesModel : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();
    void engineMatchesTheSeries();
    void stripAndMatchedText();
    void skipAnswersTheAmbiguousMatchAcrossTheSeries();
    void aPickIsAnIdMapEntryAndTheSeriesApplies();
    void ownersMapAndMatchesText();
    void aStoppedSeriesAsksForACheck();
    void aNewCheckKeepsTheAnswers();
    void nothingAppliesWhileACheckIsOutstanding();
    void threeWayStopsWhereItsOwnCheckStops();

private:
    /// The series checked against the city in @p mode with @p answers and @p match.
    SeriesReport check(int mode, const QVector<PatchResolution> &answers = {},
                       const MatchOptions &match = {});
    /// A series model of @p report, as SWMMVis builds it, owned by @p parent.
    PatchSeriesModel *seriesOf(const SeriesReport &report, double tolerance, QObject *parent);
    MatchOptions within(double tolerance, const QString &idMap = {}) const
    {
        MatchOptions m;
        m.tolerance = tolerance;
        m.idMapPath = idMap;
        return m;
    }

    series_fixture::Fixture mFixture;
    SWMM_Engine mEngine = nullptr;
};

void TestPatchSeriesModel::initTestCase()
{
    mFixture = series_fixture::build(kOutput, QStringLiteral(SCENARIO_TEST_MODEL));
    QVERIFY2(mFixture.ok(), qPrintable(mFixture.error));
    QCOMPARE(mFixture.patches.size(), 3);
    // The open model the describer reads: a copy of the city.
    const QString dir = kOutput + QStringLiteral("/open");
    QDir(dir).removeRecursively();
    QVERIFY(QDir().mkpath(dir));
    const QString open = dir + QStringLiteral("/city.gpkg");
    QVERIFY(QFile::copy(mFixture.city, open));
    mEngine = swmm_engine_create();
    QCOMPARE(swmm_engine_open(mEngine, open.toUtf8().constData(),
                              (dir + QStringLiteral("/open.rpt")).toUtf8().constData(), nullptr,
                              scenario_fixture::kGeoPackagePlugin),
             int(SWMM_OK));
}

void TestPatchSeriesModel::cleanupTestCase()
{
    if (mEngine) {
        swmm_engine_close(mEngine);
        swmm_engine_destroy(mEngine);
    }
}

SeriesReport TestPatchSeriesModel::check(int mode, const QVector<PatchResolution> &answers,
                                         const MatchOptions &match)
{
    SeriesReport report;
    const Result r =
        engine::checkPatchSeries(mFixture.city, mFixture.patches, mode, answers, match, &report);
    if (!r.ok())
        qWarning("check: %s", qPrintable(r.error));
    return report;
}

PatchSeriesModel *TestPatchSeriesModel::seriesOf(const SeriesReport &report, double tolerance,
                                                 QObject *parent)
{
    auto *series = new PatchSeriesModel(parent);
    QVector<PatchApplyModel *> models;
    QStringList paths;
    SWMM_Engine e = mEngine;
    for (const SeriesPatch &p : report.patches) {
        PatchInfo info;
        engine::inspectPatch(p.path, &info);
        auto *m = new PatchApplyModel;
        m->setTolerance(tolerance);
        m->setPatch(info, p.hasReport ? p.report : PatchReport{},
                    scenario_fixture::readText(p.path), QStringLiteral("Baseline"),
                    engineObjectDescriber([e] { return e; }), engineFlowUnits(e),
                    engineMapUnits(e));
        models << m;
        paths << p.path;
    }
    series->setPatches(models, paths);
    PatchSeriesModel::Matching matching;
    matching.byLocation = tolerance > 0;
    matching.tolerance = tolerance > 0 ? tolerance : 2.0;
    series->setMatching(matching);
    series->setCheck(report);
    return series;
}

void TestPatchSeriesModel::engineMatchesTheSeries()
{
    const SeriesReport r = check(SWMM_SCN_APPLY_STRICT, {}, within(2.0));
    QCOMPARE(r.patches.size(), 3);
    QCOMPARE(r.patches[0].status, QStringLiteral("clean"));
    QCOMPARE(r.patches[1].status, QStringLiteral("clean"));
    QCOMPARE(r.patches[2].status, QStringLiteral("conflict"));
    QCOMPARE(r.stoppedAt, 3);

    // Patch 2: C7 is CN-C7 here, found through its ends.
    const PatchChange *c7 = changeOf(r.patches[1].report, QStringLiteral("link"), "C7");
    QVERIFY(c7);
    QCOMPARE(c7->targetId, QStringLiteral("CN-C7"));
    QCOMPARE(c7->matchedBy, QStringLiteral("location"));

    // Patch 3: J4 could be MH-J4 or MH-J4B; the engine picks neither.
    const PatchChange *j4 = changeOf(r.patches[2].report, QStringLiteral("node"), "J4");
    QVERIFY(j4);
    QCOMPARE(j4->status, QStringLiteral("conflict"));
    QCOMPARE(j4->candidates.size(), 2);
    QStringList targets;
    for (const MatchCandidate &m : j4->candidates)
        targets << m.targetId;
    targets.sort();
    QCOMPARE(targets, (QStringList{QStringLiteral("MH-J4"), QStringLiteral("MH-J4B")}));

    // J7 is found by its ID, 300 ft from where the patch has it: a warning.
    const PatchChange *j7 = changeOf(r.patches[2].report, QStringLiteral("node"), "J7");
    QVERIFY(j7);
    QCOMPARE(j7->matchedBy, QStringLiteral("id"));
    QVERIFY(qAbs(j7->matchDistance - 300.0) < 0.01);
    bool warned = false;
    for (const QString &w : r.patches[2].report.warnings)
        warned = warned || w.startsWith(QStringLiteral("node J7 is matched by its ID"));
    QVERIFY2(warned, qPrintable(r.patches[2].report.warnings.join(QLatin1Char('\n'))));
}

void TestPatchSeriesModel::stripAndMatchedText()
{
    QObject owner;
    PatchSeriesModel *series = seriesOf(check(SWMM_SCN_APPLY_STRICT, {}, within(2.0)), 2.0, &owner);
    QCOMPARE(series->rowCount(), 3);
    QVERIFY(series->isSeries());
    // The patch that needs a decision is shown, in Interactive.
    QCOMPARE(series->current(), 2);
    QCOMPARE(series->mode(), PatchSeriesModel::Mode::Interactive);
    QCOMPARE(series->index(0).data(PatchSeriesModel::TitleRole).toString(),
             QStringLiteral("Fixed outfall invert"));
    QCOMPARE(series->outcome(0), QStringLiteral("Clean"));
    QCOMPARE(series->outcome(1), QStringLiteral("Clean · 1 link by its ends"));
    QCOMPARE(series->outcome(2), QStringLiteral("1 ambiguous match · 1 far match"));
    QCOMPARE(series->tone(0), PatchSeriesModel::Tone::Clean);
    QCOMPARE(series->tone(2), PatchSeriesModel::Tone::Conflict);
    QVERIFY(!series->canApply());
    QCOMPARE(series->footnote(),
             QStringLiteral("Choose J4's node to continue. Patches 1 and 2 apply as they are."));

    PatchApplyModel *second = series->patch(1);
    const int c7 = second->rowOf(QStringLiteral("link"), QStringLiteral("CN-C7"));
    QVERIFY(c7 >= 0);
    QCOMPARE(second->index(c7).data(PatchApplyModel::MatchedRole).toString(),
             QStringLiteral("CN-C7 · by its ends"));

    PatchApplyModel *third = series->patch(2);
    const int j4 = third->rowOf(QStringLiteral("node"), QStringLiteral("J4"));
    const int j7 = third->rowOf(QStringLiteral("node"), QStringLiteral("J7"));
    QVERIFY(j4 >= 0 && j7 >= 0);
    QCOMPARE(third->index(j4).data(PatchApplyModel::MatchedRole).toString(),
             QStringLiteral("2 nodes within 2.0 ft"));
    QCOMPARE(third->index(j4).data(PatchApplyModel::MatchToneRole).toInt(),
             int(PatchApplyModel::MatchTone::Ambiguous));
    QCOMPARE(third->index(j7).data(PatchApplyModel::MatchedRole).toString(),
             QStringLiteral("J7 · by ID · 300 ft apart"));
    QCOMPARE(third->farRows(), QVector<int>{j7});
    QCOMPARE(third->farText(j7),
             QStringLiteral("J7 matched by its ID, 300 ft from where the patch has it. Check "
                            "that J7 is the object meant, or match it to another in an ID map."));
    // The preview's marks: where the patch has J4, and a line to each candidate.
    const auto &b = third->blocks()[j4];
    QVERIFY(b.hasAt);
    QCOMPARE(b.at, QPointF(505.345, 862.573));
    QCOMPARE(b.lines.size(), 2);
    QCOMPARE(b.lines[0].kind, PatchApplyModel::MatchLine::Candidate);
    QCOMPARE(third->blocks()[j7].lines.size(), 1);
    QCOMPARE(third->blocks()[j7].lines[0].kind, PatchApplyModel::MatchLine::Far);
}

void TestPatchSeriesModel::skipAnswersTheAmbiguousMatchAcrossTheSeries()
{
    QObject owner;
    PatchSeriesModel *series = seriesOf(check(SWMM_SCN_APPLY_STRICT, {}, within(2.0)), 2.0, &owner);
    PatchApplyModel *third = series->patch(2);
    const QVector<int> open = third->conflicts();
    QCOMPARE(open.size(), 1);
    QSignalSpy wanted(series, &PatchSeriesModel::checkWanted);
    third->setResolution(open.front(), SWMM_SCN_KEEP_TARGET);
    QCOMPARE(wanted.count(), 0); // the last patch: nothing after it waits
    QVERIFY(series->canApply());
    QCOMPARE(series->outcome(2), QStringLiteral("1 far match"));

    // Answers are numbered across the series, after the changes of patches 1 and 2.
    const int before =
        int(series->patch(0)->report().changes.size() + series->patch(1)->report().changes.size());
    const QVector<PatchResolution> answers = series->resolutions();
    QCOMPARE(answers.size(), 1);
    QCOMPARE(answers.front().change, before + open.front());
    // The engine takes them so: the series checks clean in Interactive.
    const SeriesReport r = check(SWMM_SCN_APPLY_INTERACTIVE, answers, within(2.0));
    QCOMPARE(r.refused, QString());
    QCOMPARE(r.stoppedAt, 0);
}

void TestPatchSeriesModel::aPickIsAnIdMapEntryAndTheSeriesApplies()
{
    QObject owner;
    PatchSeriesModel *series = seriesOf(check(SWMM_SCN_APPLY_STRICT, {}, within(2.0)), 2.0, &owner);
    QSignalSpy changed(series, &PatchSeriesModel::matchingChanged);
    series->pick(QStringLiteral("node"), QStringLiteral("J4"), QStringLiteral("MH-J4"));
    QCOMPARE(changed.count(), 1);
    QCOMPARE(series->picked(QStringLiteral("node"), QStringLiteral("J4")), QStringLiteral("MH-J4"));
    const QString map = series->idMapText();
    QCOMPARE(map, QStringLiteral("kind,source,target\n# picked in SWMMVis\nnode,J4,MH-J4\n"));
    const QString mapPath = kOutput + QStringLiteral("/picks.csv");
    QVERIFY(scenario_fixture::writeText(mapPath, map));

    // What SWMMVis does on matchingChanged: check again with the map.
    series->setCheck(
        check(SWMM_SCN_APPLY_INTERACTIVE, series->resolutions(), within(2.0, mapPath)));
    PatchApplyModel *third = series->patch(2);
    const int j4 = third->rowOf(QStringLiteral("node"), QStringLiteral("MH-J4"));
    QVERIFY(j4 >= 0);
    QCOMPARE(third->index(j4).data(PatchApplyModel::MatchedRole).toString(),
             QStringLiteral("MH-J4 · by ID map"));
    QVERIFY(third->conflicts().isEmpty());
    QCOMPARE(series->outcome(2), QStringLiteral("1 far match"));
    QVERIFY(series->canApply());

    // And the series applies to a copy of the city: a revision per patch.
    const QString copy = kOutput + QStringLiteral("/applied/city.gpkg");
    QDir(kOutput + QStringLiteral("/applied")).removeRecursively();
    QVERIFY(QDir().mkpath(kOutput + QStringLiteral("/applied")));
    QVERIFY(QFile::copy(mFixture.city, copy));
    SeriesReport applied;
    const Result r =
        engine::applyPatchSeries(copy, series->paths(), int(series->mode()), series->resolutions(),
                                 within(2.0, mapPath), patch_fixture::tester(), &applied);
    QVERIFY2(r.ok(), qPrintable(r.error));
    QCOMPARE(applied.written, 3);
    const State state = engine::readState(copy);
    QVERIFY(state.ok());
    QCOMPARE(state.revisions.size(), 4);
    QCOMPARE(state.revisions.front().message, QStringLiteral("Relief at J4"));
}

void TestPatchSeriesModel::ownersMapAndMatchesText()
{
    QObject owner;
    PatchSeriesModel *series = seriesOf(check(SWMM_SCN_APPLY_STRICT, {}, within(2.0)), 2.0, &owner);
    // A two-column map is kind-less: its lines keep an empty kind.
    const QString mapPath = kOutput + QStringLiteral("/owners-map.csv");
    QVERIFY(scenario_fixture::writeText(mapPath, QStringLiteral("source,target\nO1, OF-1\n")));
    PatchSeriesModel::Matching m = series->matching();
    m.idMapPath = mapPath;
    series->setMatching(m);
    series->pick(QStringLiteral("node"), QStringLiteral("J4"), QStringLiteral("MH-J4B"));
    QCOMPARE(series->idMapText(), QStringLiteral("kind,source,target\n,O1,OF-1\n"
                                                 "# picked in SWMMVis\nnode,J4,MH-J4B\n"));
    // Save matches as an ID map…: the map, then what location matched.
    const QString matches = series->matchesText();
    QVERIFY2(matches.endsWith(QStringLiteral("# matched by location within 2.0 ft\n"
                                             "link,C7,CN-C7\n")),
             qPrintable(matches));
    QCOMPARE(series->locationMatches(), 1);
    QVERIFY(scenario_fixture::writeText(kOutput + QStringLiteral("/matches.csv"), matches));

    // A map the engine would refuse says why.
    QVERIFY(scenario_fixture::writeText(mapPath, QStringLiteral("source,target\nO1\n")));
    QString error;
    series->idMapText(&error);
    QCOMPARE(error, QStringLiteral("line 2 of the ID map has no comma"));
}

void TestPatchSeriesModel::aStoppedSeriesAsksForACheck()
{
    // Without matching, patch 2's C7 is not in the city: the series stops there.
    const SeriesReport r = check(SWMM_SCN_APPLY_STRICT);
    QCOMPARE(r.stoppedAt, 2);
    QObject owner;
    PatchSeriesModel *series = seriesOf(r, 0.0, &owner);
    QCOMPARE(series->current(), 1);
    QVERIFY(!series->isChecked(2));
    QCOMPARE(series->outcome(2), QStringLiteral("Not checked"));
    QCOMPARE(series->notChecked(2),
             QStringLiteral("Not checked until patch 2's conflicts are answered."));
    QCOMPARE(series->tone(2), PatchSeriesModel::Tone::NotChecked);
    QVERIFY(series->patch(2)->rowCount() == 0);

    // Answering patch 2's conflicts asks for the check that reaches patch 3.
    QSignalSpy wanted(series, &PatchSeriesModel::checkWanted);
    PatchApplyModel *second = series->patch(1);
    for (int change : second->conflicts())
        second->setResolution(change, SWMM_SCN_KEEP_TARGET);
    QCOMPARE(wanted.count(), 1);
    series->setCheck(check(int(series->mode()), series->resolutions()));
    QVERIFY(series->isChecked(2));
    QVERIFY(series->patch(2)->rowCount() > 0);
    // The answers survived the check.
    QVERIFY(!second->conflicts().isEmpty());
    for (int change : second->conflicts())
        QVERIFY(second->isResolved(change));
}

void TestPatchSeriesModel::aNewCheckKeepsTheAnswers()
{
    QObject owner;
    const SeriesReport r = check(SWMM_SCN_APPLY_STRICT, {}, within(2.0));
    PatchSeriesModel *series = seriesOf(r, 2.0, &owner);
    PatchApplyModel *third = series->patch(2);
    const int j4 = third->conflicts().front();
    third->setResolution(j4, SWMM_SCN_KEEP_TARGET);
    series->setCheck(r);
    QCOMPARE(third->conflicts().size(), 1);
    QVERIFY(third->isResolved(third->conflicts().front()));
    QCOMPARE(third->resolution(third->conflicts().front())->choice, int(SWMM_SCN_KEEP_TARGET));
    QCOMPARE(series->mode(), PatchSeriesModel::Mode::Interactive);
}

void TestPatchSeriesModel::nothingAppliesWhileACheckIsOutstanding()
{
    QObject owner;
    const SeriesReport r = check(SWMM_SCN_APPLY_STRICT, {}, within(2.0));
    PatchSeriesModel *series = seriesOf(r, 2.0, &owner);
    PatchApplyModel *third = series->patch(2);
    third->setResolution(third->conflicts().front(), SWMM_SCN_KEEP_TARGET);
    QVERIFY(series->canApply());
    // Another tolerance may match other objects: what is shown is out of date.
    PatchSeriesModel::Matching m = series->matching();
    m.tolerance = 5.0;
    series->setMatching(m);
    QVERIFY(series->isChecking());
    QVERIFY(!series->canApply());
    QCOMPARE(series->footnote(), QStringLiteral("Checking…"));
    // A check that could not run says why, and nothing applies.
    series->setCheckFailed(QStringLiteral("cannot read the ID map x.csv"));
    QVERIFY(!series->canApply());
    QVERIFY(series->warns());
    QCOMPARE(series->footnote(), QStringLiteral("Could not check: cannot read the ID map x.csv"));
    series->setCheck(r);
    QVERIFY(series->canApply());
    // So does another mode, which moves where a series stops.
    QSignalSpy wanted(series, &PatchSeriesModel::checkWanted);
    series->setMode(PatchSeriesModel::Mode::Force);
    QCOMPARE(wanted.count(), 1);
    QVERIFY(!series->canApply());
}

void TestPatchSeriesModel::threeWayStopsWhereItsOwnCheckStops()
{
    // The two checks can stop at different patches: the shown mode's says which are checked.
    QObject owner;
    const SeriesReport all = check(SWMM_SCN_APPLY_STRICT, {}, within(2.0));
    const SeriesReport stopped = check(SWMM_SCN_APPLY_STRICT);
    PatchSeriesModel *series = seriesOf(all, 2.0, &owner);
    series->setMode(PatchSeriesModel::Mode::ThreeWay);
    QCOMPARE(series->mode(), PatchSeriesModel::Mode::Interactive); // refused: no such check
    series->setCheck(all, &stopped);
    QVERIFY(series->isChecked(2));
    series->setMode(PatchSeriesModel::Mode::ThreeWay);
    QCOMPARE(series->mode(), PatchSeriesModel::Mode::ThreeWay);
    series->setCheck(all, &stopped);
    QVERIFY(!series->isChecked(2));
    for (int k = 0; k < 3; ++k)
        QCOMPARE(series->patch(k)->mode(), PatchSeriesModel::Mode::ThreeWay);
    // Without it any more, the series falls back to Interactive.
    series->setCheck(all);
    QCOMPARE(series->mode(), PatchSeriesModel::Mode::Interactive);
    QVERIFY(series->isChecked(2));
}

QTEST_MAIN(TestPatchSeriesModel)
#include "test_patch_series_model.moc"
