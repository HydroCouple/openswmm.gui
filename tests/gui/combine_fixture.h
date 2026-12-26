/**
 * @file      combine_fixture.h
 * @brief     A project where Combine into finds every result screen 13 draws.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Built from the site drainage model with the engine, with a control rule added:
 *
 *   Baseline  R1 Imported; R2 Calibrate roughness (C4 0.05 to 0.045, C6 0.05 to 0.045,
 *             C7 0.016 to 0.014, C9 0.05 to 0.045); R4 Lower the outfall (O1 4962 to 4961.5,
 *             the rule's depth 4 to 4.5)
 *   Alt A     from R1: R3 Upsize C4 and C9 (depth 3 to 3.5; C4's roughness 0.05 to 0.04);
 *             R5 Upsize C11 and add J12 (C11 4.75 to 5 ft, J12 added, J1's depth 3 to 4,
 *             the rule's priority 1 to 2); the working copy is on Alt A, with nothing uncommitted
 *
 * Combining Alt A into Baseline: C4's roughness is a conflict and its depth is taken; C9 keeps
 * both sides' changes; the rule merges line by line; C11 is an adjacent edit (it ends at O1,
 * which Baseline lowered); J12, J1, C6, C7 and O1 are clean.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef COMBINE_FIXTURE_H
#define COMBINE_FIXTURE_H

#include "patch_fixture.h"

namespace combine_fixture
{

using scenario_fixture::Edit;

/// A conduit's roughness in [CONDUITS]: the line up to it is @p head.
inline Edit roughness(const char *head, const char *from, const char *to)
{
    return {QStringLiteral("^(%1\\s+)%2").arg(QLatin1String(head), QLatin1String(from)),
            QStringLiteral("\\1%1").arg(QLatin1String(to))};
}

/// A trapezoidal conduit's depth in [XSECTIONS], 3 to @p depth.
inline Edit trapezoidDepth(const char *link, const char *depth)
{
    return {QStringLiteral("^(%1\\s+TRAPEZOIDAL\\s+)3(\\s)").arg(QLatin1String(link)),
            QStringLiteral("\\1%1\\2").arg(QLatin1String(depth))};
}

struct Fixture {
    QString project;
    QString revisions[6]; ///< R1 is revisions[1].
    QString textAltA;     ///< Alt A's model text (R5), for a test that edits its working copy.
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
    QVector<Edit> imported = patch_fixture::pinnedDepths();
    imported.push_back({QStringLiteral("^\\[REPORT\\]"),
                        QStringLiteral("[CONTROLS]\nRULE OUTLET_OPEN\nIF NODE J11 DEPTH > 4\n"
                                       "THEN CONDUIT C11 STATUS = OPEN\nPRIORITY 1\n\n[REPORT]")});
    if (!b.save(imported))
        return failed(QStringLiteral("save R1"));
    f.revisions[1] = b.commit(QStringLiteral("Imported site_drainage_model.inp"));
    if (f.revisions[1].isEmpty())
        return failed(QStringLiteral("commit R1"));
    const QString textR1 = b.text();

    const auto commit = [&](int n, const QVector<Edit> &edits, const QString &message) {
        if (!b.save(edits))
            return false;
        f.revisions[n] = b.commit(message);
        return !f.revisions[n].isEmpty();
    };
    if (!commit(2,
                {roughness("C4\\s+J4\\s+J5\\s+133\\.00", "0\\.05", "0.045"),
                 roughness("C6\\s+J7\\s+J6\\s+140\\.00", "0\\.05", "0.045"),
                 roughness("C7\\s+J6\\s+J8\\s+95\\.00", "0\\.016", "0.014"),
                 roughness("C9\\s+J9\\s+J10\\s+320\\.00", "0\\.05", "0.045")},
                QStringLiteral("Calibrate roughness")))
        return failed(QStringLiteral("R2"));
    const QString textR2 = b.text();

    if (!b.createScenario(QStringLiteral("Alt A"), f.revisions[1],
                          QStringLiteral("upsized trunk")) ||
        !b.switchTo(QStringLiteral("Alt A"), textR1))
        return failed(QStringLiteral("Alt A"));
    if (!commit(3,
                {trapezoidDepth("C4", "3.5"), trapezoidDepth("C9", "3.5"),
                 roughness("C4\\s+J4\\s+J5\\s+133\\.00", "0\\.05", "0.04")},
                QStringLiteral("Upsize C4 and C9")))
        return failed(QStringLiteral("R3"));
    const QString textR3 = b.text();

    if (!b.switchTo(QStringLiteral("Baseline"), textR2) ||
        !commit(4,
                {{QStringLiteral("^(O1\\s+)4962(\\s)"), QStringLiteral("\\14961.5\\2")},
                 {QStringLiteral("^(IF NODE J11 DEPTH > )4$"), QStringLiteral("\\14.5")}},
                QStringLiteral("Lower the outfall")))
        return failed(QStringLiteral("R4"));

    if (!b.switchTo(QStringLiteral("Alt A"), textR3) ||
        !commit(5,
                {{QStringLiteral("^(C11\\s+CIRCULAR\\s+)4\\.75(\\s)"), QStringLiteral("\\15\\2")},
                 {QStringLiteral("^(J1\\s+4973\\s+)3(\\s)"), QStringLiteral("\\14\\2")},
                 {QStringLiteral("^(J11\\s+4963\\s)"),
                  QStringLiteral("J12              4963.5     4          0          0          0"
                                 "\n\\1")},
                 {QStringLiteral("^(J11\\s+1334\\.823\\s)"),
                  QStringLiteral("J12              1350.000           520.000\n\\1")},
                 {QStringLiteral("^(PRIORITY )1$"), QStringLiteral("\\12")}},
                QStringLiteral("Upsize C11 and add J12")))
        return failed(QStringLiteral("R5"));
    f.textAltA = b.text();
    f.project = b.project();
    return f;
}

} // namespace combine_fixture

#endif // COMBINE_FIXTURE_H
