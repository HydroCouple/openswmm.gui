/**
 * @file      patch_fixture.h
 * @brief     A project and a patch that conflicts with it, as screen 04 draws them.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Built from the site drainage model with the engine:
 *
 *   Baseline  R1 Imported
 *   Alt A     from R1: R2 Reroute J3 into J5 and upsize C7 (C12 added, C3 removed with its tag,
 *             C7's diameter and roughness, J4's invert 4971 to 4970.5, J7 moved, which moves C6)
 *   Alt B     from R1: R3 Underdrain tie-in (J4's invert 4971 to 4970, J7 moved as Alt A moves
 *             it), by the agent openswmm.mcp; the working copy is on Alt B
 *
 * and Baseline to Alt A exported as reroute-j3.swmmpatch beside the project. Checked against
 * Alt B, the patch has four clean objects (C12, C3, C7 and the TAGS section), two Alt B already
 * has (J7 and C6) and one conflict (J4).
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef PATCH_FIXTURE_H
#define PATCH_FIXTURE_H

#include "scenario_fixture.h"

#include <utility>

namespace patch_fixture
{

using scenario_fixture::Edit;

inline openswmmvis::history::Actor tester()
{
    openswmmvis::history::Actor who;
    who.author = QStringLiteral("Ada Modeler");
    who.app = QStringLiteral("patch_fixture");
    return who;
}

/// Depths that fit every link the fixture gives a node (see test_scenario_models).
inline QVector<Edit> pinnedDepths()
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

inline Edit movesJ7()
{
    return {QStringLiteral("^(J7\\s+)831\\.398(\\s+)709\\.035"),
            QStringLiteral("\\1853.598\\2722.435")};
}

inline QVector<Edit> altAEdits()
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
        {QStringLiteral("^(C7\\s+CIRCULAR\\s+)3\\.5(\\s)"), QStringLiteral("\\14.0\\2")},
        {QStringLiteral("^(C7\\s+J6\\s+J8\\s+95\\.00\\s+)0\\.016"), QStringLiteral("\\10.013")},
        {QStringLiteral("^(J4\\s+)4971(\\s)"), QStringLiteral("\\14970.5\\2")},
        movesJ7(),
    };
}

struct Fixture {
    QString project;
    QString patch;
    QString revisions[4]; ///< R1 is revisions[1].
    QString error;

    bool ok() const { return error.isEmpty(); }
};

/// Alt B's edits: J4's invert 4971 to 4970 and J7 moved as Alt A moves it.
inline QVector<Edit> altBEdits()
{
    return {{QStringLiteral("^(J4\\s+)4971(\\s)"), QStringLiteral("\\14970\\2")}, movesJ7()};
}

/// Build the project in @p dir (emptied first) from @p baseInp; Alt B commits @p altB.
inline Fixture build(const QString &dir, const QString &baseInp,
                     const QVector<Edit> &altB = altBEdits())
{
    Fixture f;
    scenario_fixture::Builder b(dir, baseInp);
    const auto failed = [&](const QString &step) {
        f.error = step + QStringLiteral(": ") + b.error();
        return f;
    };
    if (!b.save(pinnedDepths()))
        return failed(QStringLiteral("save R1"));
    f.revisions[1] = b.commit(QStringLiteral("Imported site_drainage_model.inp"));
    if (f.revisions[1].isEmpty())
        return failed(QStringLiteral("commit R1"));
    const QString textR1 = b.text();

    if (!b.createScenario(QStringLiteral("Alt A"), f.revisions[1]) ||
        !b.switchTo(QStringLiteral("Alt A"), textR1) || !b.save(altAEdits()))
        return failed(QStringLiteral("Alt A"));
    f.revisions[2] = b.commit(QStringLiteral("Reroute J3 into J5 and upsize C7"));
    if (f.revisions[2].isEmpty())
        return failed(QStringLiteral("commit R2"));

    f.patch = QDir(dir).filePath(QStringLiteral("reroute-j3.swmmpatch"));
    const openswmmvis::history::Result exported = openswmmvis::history::engine::exportPatch(
        b.project(), QStringLiteral("Baseline"), QStringLiteral("Alt A"),
        QStringLiteral("Reroute J3 into J5 and upsize C7"), tester(), f.patch);
    if (!exported.ok()) {
        f.error = QStringLiteral("export: ") + exported.error;
        return f;
    }

    if (!b.createScenario(QStringLiteral("Alt B"), f.revisions[1],
                          QStringLiteral("green infrastructure")) ||
        !b.switchTo(QStringLiteral("Alt B"), textR1) || !b.save(altB))
        return failed(QStringLiteral("Alt B"));
    f.revisions[3] = b.commit(QStringLiteral("Underdrain tie-in for the S3 bioretention"),
                              QStringLiteral("Ada Modeler"), QStringLiteral("openswmm.mcp"));
    if (f.revisions[3].isEmpty())
        return failed(QStringLiteral("commit R3"));
    f.project = b.project();
    return f;
}

} // namespace patch_fixture

#endif // PATCH_FIXTURE_H
