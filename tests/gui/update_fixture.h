/**
 * @file      update_fixture.h
 * @brief     A project whose scenarios Update from Baseline finds in every state screen 05 draws.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Built from the site drainage model with the engine:
 *
 *   Baseline  R1 Imported; R8 Fix outfall invert (O1 4962 to 4961)
 *   Alt A     from R1: R2 Upsize C7 (3.5 to 4.0 ft), run once (Run A)
 *   Alt B     from R1: R3 Underdrain tie-in (J4's invert 4971 to 4970)
 *   Alt C     from R1: R4 Raise the outfall to hold tailwater (O1 4962 to 4962.5)
 *   Alt G     from R1: R5 Raise the outfall for 2050 tides (O1 4962 to 4963)
 *   Alt H     from Alt A: R6 Deepen J8 (4 to 5 ft)
 *   Alt J     from R1: R7 Smooth C8 (0.05 to 0.04), and C9 0.05 to 0.045 saved, not committed;
 *             the working copy is on Alt J
 *   Alt F     from R8, with no changes of its own
 *
 * Updated from Baseline (rebase, children too): Alt A, Alt B and Alt H (after Alt A) are clean,
 * Alt C and Alt G have the same conflict (O1's invert), Alt F is up to date and Alt J must commit
 * first.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef UPDATE_FIXTURE_H
#define UPDATE_FIXTURE_H

#include "patch_fixture.h"

namespace update_fixture
{

using scenario_fixture::Edit;

/// O1's invert, 4962 in the model, set to @p invert.
inline Edit outfallInvert(const char *invert)
{
    return {QStringLiteral("^(O1\\s+)4962(\\s)"),
            QStringLiteral("\\1%1\\2").arg(QLatin1String(invert))};
}

struct Fixture {
    QString project;
    QString revisions[9]; ///< R1 is revisions[1].
    QString error;

    bool ok() const { return error.isEmpty(); }
};

/// Build the project in @p dir (emptied first) from @p baseInp.
inline Fixture build(const QString &dir, const QString &baseInp)
{
    Fixture f;
    scenario_fixture::Builder b(dir, baseInp);
    const auto failed = [&](const QString &step) {
        f.error = step + QStringLiteral(": ") + b.error();
        return f;
    };
    if (!b.save(patch_fixture::pinnedDepths()))
        return failed(QStringLiteral("save R1"));
    f.revisions[1] = b.commit(QStringLiteral("Imported site_drainage_model.inp"));
    if (f.revisions[1].isEmpty())
        return failed(QStringLiteral("commit R1"));
    const QString textR1 = b.text();

    // One scenario from @p from with one revision of @p edits.
    const auto scenario = [&](int n, const QString &name, const QString &description,
                              const QString &from, const QString &text, const QVector<Edit> &edits,
                              const QString &message) {
        if (!b.createScenario(name, from, description) || !b.switchTo(name, text) || !b.save(edits))
            return false;
        f.revisions[n] = b.commit(message);
        return !f.revisions[n].isEmpty();
    };
    if (!scenario(
            2, QStringLiteral("Alt A"), QStringLiteral("upsized trunk"), f.revisions[1], textR1,
            {{QStringLiteral("^(C7\\s+CIRCULAR\\s+)3\\.5(\\s)"), QStringLiteral("\\14.0\\2")}},
            QStringLiteral("Upsize C7")))
        return failed(QStringLiteral("Alt A"));
    const QString textA = b.text();
    if (!b.run(true))
        return failed(QStringLiteral("run Alt A"));
    if (!scenario(3, QStringLiteral("Alt B"), QStringLiteral("green infrastructure"),
                  f.revisions[1], textR1,
                  {{QStringLiteral("^(J4\\s+)4971(\\s)"), QStringLiteral("\\14970\\2")}},
                  QStringLiteral("Underdrain tie-in")))
        return failed(QStringLiteral("Alt B"));
    if (!scenario(4, QStringLiteral("Alt C"), QStringLiteral("detention at J6"), f.revisions[1],
                  textR1, {outfallInvert("4962.5")},
                  QStringLiteral("Raise the outfall to hold tailwater")))
        return failed(QStringLiteral("Alt C"));
    if (!scenario(5, QStringLiteral("Alt G"), QStringLiteral("2050 rainfall"), f.revisions[1],
                  textR1, {outfallInvert("4963")},
                  QStringLiteral("Raise the outfall for 2050 tides")))
        return failed(QStringLiteral("Alt G"));
    if (!scenario(6, QStringLiteral("Alt H"), QStringLiteral("storage at J8"),
                  QStringLiteral("Alt A"), textA,
                  {{QStringLiteral("^(J8\\s+[0-9.]+\\s+)4(\\s)"), QStringLiteral("\\15\\2")}},
                  QStringLiteral("Deepen J8")))
        return failed(QStringLiteral("Alt H"));
    if (!scenario(7, QStringLiteral("Alt J"), QStringLiteral("roughness sensitivity"),
                  f.revisions[1], textR1,
                  {{QStringLiteral("^(C8\\s+J8\\s+J9\\s+166\\.00\\s+)0\\.05"),
                    QStringLiteral("\\10.04")}},
                  QStringLiteral("Smooth C8")))
        return failed(QStringLiteral("Alt J"));
    const QString textJ = b.text();

    if (!b.switchTo(QStringLiteral("Baseline"), textR1) || !b.save({outfallInvert("4961")}))
        return failed(QStringLiteral("Baseline"));
    f.revisions[8] = b.commit(QStringLiteral("Fix outfall invert"));
    if (f.revisions[8].isEmpty())
        return failed(QStringLiteral("commit R8"));
    if (!b.createScenario(QStringLiteral("Alt F"), QStringLiteral("Baseline"),
                          QStringLiteral("inlet capacity")))
        return failed(QStringLiteral("Alt F"));

    // Alt J is open, with an edit saved and not committed.
    if (!b.switchTo(QStringLiteral("Alt J"), textJ) ||
        !b.save({{QStringLiteral("^(C9\\s+J9\\s+J10\\s+320\\.00\\s+)0\\.05"),
                  QStringLiteral("\\10.045")}}))
        return failed(QStringLiteral("Alt J's edit"));
    f.project = b.project();
    return f;
}

} // namespace update_fixture

#endif // UPDATE_FIXTURE_H
