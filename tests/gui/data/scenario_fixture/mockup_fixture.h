/**
 * @file      mockup_fixture.h
 * @brief     The scenario management mockups' project, scripted through the engine API.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Built from examples/site_drainage/site_drainage_model.inp, so that the main window can show the
 * state the design's screens 01 to 04 draw (HydroCouple/openswmm.gui#20, S10):
 *
 *   Baseline  R1 Imported site_drainage_model.inp
 *             R2 Fixed outfall invert (O1 4962 to 4961.5)                     Run A
 *             R3 Calibrated roughness (C1 0.05 to 0.045), milestone           Run B
 *                "Permit submittal"
 *   Alt A     from R2, "upsized trunk":
 *             R4 Upsize C4 and C5 to 3.5 ft (their depth 3 to 3.5)
 *             R5 Relief storage at J8 (J8's ponded area 0 to 2000)            Run C
 *   Alt B     from R3, "green infrastructure", by the agent openswmm.mcp:
 *             R6 Bioretention on S3 and S5 (S3 39.5 to 30 % impervious, S5 87.7 to 75; also
 *                J4's invert 4971 to 4970 for the underdrain and J7 moved to the surveyed spot)
 *
 * The working copy is on Alt A at R5 with five uncommitted changes and six journal entries:
 * C12 added (J3 to J5, 1.5 ft circular), C3 removed (with its tag), C6's depth 3 to 3.5 ft and
 * roughness 0.05 to 0.04, J4's invert 4971 to 4970.5 and J7 moved by (+22.2, +13.4) ft, which
 * also moves C6's end.
 *
 * For screen 04 a copy of the project commits the working copy as R7 "Reroute J3 into J5 and
 * upsize C6", exports R5 to R7 as upsize-trunk.swmmpatch and switches to Alt B, where J7 is
 * already in the patch's spot and J4 conflicts (Alt B has 4970, the patch expects 4971).
 *
 * README.md beside this file maps the mockup's IDs to the model's.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef MOCKUP_FIXTURE_H
#define MOCKUP_FIXTURE_H

#include "../../patch_fixture.h"
#include "../../scenario_fixture.h"
#include "history/scenariohistory.h"

#include <QDir>
#include <QFile>
#include <QMap>
#include <QString>

namespace mockup_fixture
{

using scenario_fixture::Edit;

inline constexpr const char *kFileName = "site_drainage_model.gpkg";

struct Fixture {
    QString project;      ///< The working copy on Alt A with five uncommitted changes.
    QString patchProject; ///< Screen 04's copy: R7 committed on Alt A, the working copy on Alt B.
    QString patch;        ///< upsize-trunk.swmmpatch: Alt A, R5 to R7.
    QMap<QString, QString> revisions; ///< "R1" to "R7" and their IDs.
    QString error;

    bool ok() const { return error.isEmpty(); }
};

inline openswmmvis::history::Actor modeler()
{
    openswmmvis::history::Actor who;
    who.author = QStringLiteral("Ada Modeler");
    who.app = QStringLiteral("mockup_fixture");
    return who;
}

/// The five uncommitted changes of the working copy.
inline QVector<Edit> workingCopyEdits()
{
    return {
        {QStringLiteral("^(C11\\s+J11\\s+O1[^\\n]*\\n)"),
         QStringLiteral("\\1C12              J3               J5               231.00     "
                        "0.013      0          0          0          0         \n")},
        {QStringLiteral("^(C11\\s+CIRCULAR[^\\n]*\\n)"),
         QStringLiteral("\\1C12              CIRCULAR     1.5              0          0          "
                        "0          1                    \n")},
        {QStringLiteral("^C3\\s+J3\\s+J4[^\\n]*\\n"), QString()},
        {QStringLiteral("^C3\\s+CIRCULAR[^\\n]*\\n"), QString()},
        {QStringLiteral("^Link\\s+C3\\s[^\\n]*\\n"), QString()},
        {QStringLiteral("^(C6\\s+TRAPEZOIDAL\\s+)3(\\s)"), QStringLiteral("\\13.5\\2")},
        {QStringLiteral("^(C6\\s+J7\\s+J6\\s+140\\.00\\s+)0\\.05(\\s)"),
         QStringLiteral("\\10.04\\2")},
        {QStringLiteral("^(J4\\s+)4971(\\s)"), QStringLiteral("\\14970.5\\2")},
        patch_fixture::movesJ7(),
    };
}

/// The working copy's journal: what each edit was for, as a session records it.
inline bool writeJournal(const QString &project, QString *error)
{
    const std::pair<const char *, const char *> entries[] = {
        {"Drawn on the map to reroute J3 into J5", "[{\"kind\":\"link\",\"id\":\"C12\"}]"},
        {"Set C12 to a 1.5 ft circular pipe", "[{\"kind\":\"link\",\"id\":\"C12\"}]"},
        {"Deleted after C12 took over the J3 flow; impact check found no other references",
         "[{\"kind\":\"link\",\"id\":\"C3\"}]"},
        {"Bulk edit: deepen C6 to 3.5 ft and reline", "[{\"kind\":\"link\",\"id\":\"C6\"}]"},
        {"Edited in Properties to match the as-built survey",
         "[{\"kind\":\"node\",\"id\":\"J4\"}]"},
        {"Dragged on the map to match the surveyed manhole", "[{\"kind\":\"node\",\"id\":\"J7\"}]"},
    };
    for (const auto &[description, refs] : entries) {
        const auto r = openswmmvis::history::engine::journalAppend(
            project, QStringLiteral("mockup-fixture-session"), QString::fromUtf8(description),
            QString::fromUtf8(refs), modeler());
        if (!r.ok()) {
            *error = QStringLiteral("journal: ") + r.error;
            return false;
        }
    }
    return true;
}

/// Build the project in @p dir (emptied first) from @p baseInp: the main project in
/// @p dir/main and screen 04's copy in @p dir/patch.
inline Fixture build(const QString &dir, const QString &baseInp)
{
    Fixture f;
    scenario_fixture::Builder b(dir + QStringLiteral("/main"), baseInp,
                                QString::fromLatin1(kFileName));
    const auto failed = [&](const QString &step) {
        f.error = step + QStringLiteral(": ") + b.error();
        return f;
    };
    const auto commit = [&](const QString &label, const QString &message,
                            const QString &agent = {}) {
        f.revisions.insert(label, b.commit(message, QStringLiteral("Ada Modeler"), agent));
        return !f.revisions.value(label).isEmpty();
    };

    // Baseline. Runs name their writers as SWMMVis does, so the model names no output paths. J7
    // gets room for C6 at 3.5 ft, so the working copy's C6 leaves J7's depth alone.
    QVector<Edit> depths = patch_fixture::pinnedDepths();
    depths.push_back({QStringLiteral("^(J7\\s+4971\\.5\\s+)3(\\s)"), QStringLiteral("\\14\\2")});
    if (!b.save(depths) ||
        !commit(QStringLiteral("R1"), QStringLiteral("Imported site_drainage_model.inp")))
        return failed(QStringLiteral("R1"));
    if (!b.save({{QStringLiteral("^(O1\\s+)4962(\\s)"), QStringLiteral("\\14961.5\\2")}}) ||
        !commit(QStringLiteral("R2"), QStringLiteral("Fixed outfall invert")) || !b.run(true))
        return failed(QStringLiteral("R2 and Run A"));
    const QString textR2 = b.text();
    if (!b.save({{QStringLiteral("^(C1\\s+J1\\s+J5\\s+185\\.00\\s+)0\\.05(\\s)"),
                  QStringLiteral("\\10.045\\2")}}) ||
        !commit(QStringLiteral("R3"), QStringLiteral("Calibrated roughness")) ||
        !b.tag(QStringLiteral("Permit submittal"), f.revisions.value(QStringLiteral("R3"))) ||
        !b.run(true))
        return failed(QStringLiteral("R3 and Run B"));
    const QString textR3 = b.text();

    // Alt A from R2.
    if (!b.createScenario(QStringLiteral("Alt A"), f.revisions.value(QStringLiteral("R2")),
                          QStringLiteral("upsized trunk")) ||
        !b.switchTo(QStringLiteral("Alt A"), textR2) ||
        !b.save(
            {{QStringLiteral("^(C4\\s+TRAPEZOIDAL\\s+)3(\\s)"), QStringLiteral("\\13.5\\2")},
             {QStringLiteral("^(C5\\s+TRAPEZOIDAL\\s+)3(\\s)"), QStringLiteral("\\13.5\\2")}}) ||
        !commit(QStringLiteral("R4"), QStringLiteral("Upsize C4 and C5 to 3.5 ft")))
        return failed(QStringLiteral("R4"));
    if (!b.save({{QStringLiteral("^(J8\\s+4966\\.5\\s+4\\s+0\\s+0\\s+)0(\\s)"),
                  QStringLiteral("\\12000\\2")}}) ||
        !commit(QStringLiteral("R5"), QStringLiteral("Relief storage at J8")) || !b.run(true))
        return failed(QStringLiteral("R5 and Run C"));
    const QString textR5 = b.text();

    // Alt B from R3, by an agent.
    if (!b.createScenario(QStringLiteral("Alt B"), f.revisions.value(QStringLiteral("R3")),
                          QStringLiteral("green infrastructure")) ||
        !b.switchTo(QStringLiteral("Alt B"), textR3) ||
        !b.save({{QStringLiteral("^(S3\\s+RainGage\\s+J3\\s+3\\.74\\s+)39\\.5(\\s)"),
                  QStringLiteral("\\130\\2")},
                 {QStringLiteral("^(S5\\s+RainGage\\s+J10\\s+4\\.79\\s+)87\\.7(\\s)"),
                  QStringLiteral("\\175\\2")},
                 {QStringLiteral("^(J4\\s+)4971(\\s)"), QStringLiteral("\\14970\\2")},
                 patch_fixture::movesJ7()}) ||
        !commit(QStringLiteral("R6"), QStringLiteral("Bioretention on S3 and S5"),
                QStringLiteral("openswmm.mcp")))
        return failed(QStringLiteral("R6"));

    // The working copy: back on Alt A, five uncommitted changes and their journal.
    if (!b.switchTo(QStringLiteral("Alt A"), textR5) || !b.save(workingCopyEdits()))
        return failed(QStringLiteral("working copy"));
    f.project = b.project();
    if (!writeJournal(f.project, &f.error))
        return f;

    // Screen 04's copy: R7 on Alt A, exported, then the working copy on Alt B.
    const QString patchDir = dir + QStringLiteral("/patch");
    QDir(patchDir).removeRecursively();
    QDir().mkpath(patchDir);
    f.patchProject = QDir(patchDir).filePath(QString::fromLatin1(kFileName));
    f.patch = QDir(patchDir).filePath(QStringLiteral("upsize-trunk.swmmpatch"));
    if (!QFile::copy(f.project, f.patchProject)) {
        f.error = QStringLiteral("cannot copy the project to ") + f.patchProject;
        return f;
    }
    namespace engine = openswmmvis::history::engine;
    scenario_fixture::nextSecond();
    const QString title = QStringLiteral("Reroute J3 into J5 and upsize C6");
    const auto r7 = engine::commit(f.patchProject, title, modeler());
    if (!r7.ok()) {
        f.error = QStringLiteral("R7: ") + r7.error;
        return f;
    }
    f.revisions.insert(QStringLiteral("R7"), r7.value);
    const auto exported =
        engine::exportPatch(f.patchProject, f.revisions.value(QStringLiteral("R5")), r7.value,
                            title, modeler(), f.patch);
    if (!exported.ok()) {
        f.error = QStringLiteral("export: ") + exported.error;
        return f;
    }
    const auto switched =
        engine::switchTo(f.patchProject, QStringLiteral("Alt B"), SWMM_SCN_REFUSE, modeler());
    if (!switched.ok())
        f.error = QStringLiteral("switch to Alt B: ") + switched.error;
    return f;
}

} // namespace mockup_fixture

#endif // MOCKUP_FIXTURE_H
