/**
 * @file      series_fixture.h
 * @brief     A patch series and a project whose objects it must match by location (screen 18).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Built from the site drainage model with the engine:
 *
 *   source.gpkg  Baseline R1 Imported
 *                Alt A    R2 Fixed outfall invert (O1 4962 to 4961.5), Ada Modeler
 *                         R3 Upsize C7 to 4.0 ft, Ada Modeler
 *                         R4 Relief at J4 (J4's invert 4971 to 4970.5, J7's depth 3 to 3.5),
 *                            Grace Hydro
 *   series/      0001 to 0003, one patch per Alt A revision after Baseline
 *   city.gpkg    Baseline: the same network as another utility numbers it. J4 is MH-J4, with
 *                MH-J4B on the same spot; C7 is CN-C7; J7 lies 300 ft east of where the
 *                source has it.
 *
 * Checked against city.gpkg within 2.0 ft, patch 1 is clean (O1 by its ID), patch 2 is clean
 * (C7 matched through its ends as CN-C7), and patch 3 has one ambiguous match (J4: MH-J4 or
 * MH-J4B) and one far ID match (J7).
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef SERIES_FIXTURE_H
#define SERIES_FIXTURE_H

#include "patch_fixture.h"

#include <QStringList>

namespace series_fixture
{

using scenario_fixture::Edit;

struct Fixture {
    QString source;
    QString city;
    QString folder;      ///< The series' patches.
    QStringList patches; ///< In order.
    QString error;
    bool ok() const { return error.isEmpty(); }
};

/// The city's numbering of the network (see the file comment).
inline QVector<Edit> cityEdits()
{
    return {
        {QStringLiteral("\\bJ4\\b"), QStringLiteral("MH-J4")},
        {QStringLiteral("^(MH-J4\\s+4971\\s+4\\s[^\\n]*\\n)"),
         QStringLiteral("\\1MH-J4B           4971       4          0          0          0         "
                        "\n")},
        {QStringLiteral("^(MH-J4\\s+505\\.345\\s+862\\.573[^\\n]*\\n)"),
         QStringLiteral("\\1MH-J4B           505.345            862.573           \n")},
        {QStringLiteral("\\bC7\\b"), QStringLiteral("CN-C7")},
        {QStringLiteral("^(J7\\s+)831\\.398(\\s+709\\.035)"), QStringLiteral("\\11131.398\\2")},
    };
}

/// Build both projects and the series in @p dir (emptied first) from @p baseInp.
inline Fixture build(const QString &dir, const QString &baseInp)
{
    using openswmmvis::history::Result;
    namespace engine = openswmmvis::history::engine;
    Fixture f;
    scenario_fixture::Builder source(dir + QStringLiteral("/source"), baseInp,
                                     QStringLiteral("source.gpkg"));
    const auto failed = [&f](const QString &step, const QString &why) {
        f.error = step + QStringLiteral(": ") + why;
        return f;
    };
    if (!source.save(patch_fixture::pinnedDepths()))
        return failed(QStringLiteral("save R1"), source.error());
    const QString r1 = source.commit(QStringLiteral("Imported site_drainage_model.inp"));
    if (r1.isEmpty() || !source.createScenario(QStringLiteral("Alt A"), r1) ||
        !source.switchTo(QStringLiteral("Alt A"), source.text()))
        return failed(QStringLiteral("Alt A"), source.error());
    const struct {
        const char *message;
        const char *author;
        QVector<Edit> edits;
    } commits[] = {
        {"Fixed outfall invert",
         "Ada Modeler",
         {{QStringLiteral("^(O1\\s+)4962(\\s)"), QStringLiteral("\\14961.5\\2")}}},
        {"Upsize C7 to 4.0 ft",
         "Ada Modeler",
         {{QStringLiteral("^(C7\\s+CIRCULAR\\s+)3\\.5(\\s)"), QStringLiteral("\\14.0\\2")}}},
        {"Relief at J4",
         "Grace Hydro",
         {{QStringLiteral("^(J4\\s+)4971(\\s)"), QStringLiteral("\\14970.5\\2")},
          {QStringLiteral("^(J7\\s+4971\\.5\\s+)3(\\s)"), QStringLiteral("\\13.5\\2")}}},
    };
    for (const auto &c : commits)
        if (!source.save(c.edits) ||
            source.commit(QLatin1String(c.message), QLatin1String(c.author)).isEmpty())
            return failed(QLatin1String(c.message), source.error());
    f.source = source.project();

    f.folder = dir + QStringLiteral("/series");
    QDir(f.folder).removeRecursively();
    openswmmvis::history::SeriesReport written;
    const Result series = engine::createPatchSeries(f.source, QStringLiteral("Baseline"),
                                                    QStringLiteral("Alt A"), f.folder, &written);
    if (!series.ok())
        return failed(QStringLiteral("series"), series.error);
    for (const auto &p : written.patches)
        if (!p.path.isEmpty())
            f.patches << p.path;

    scenario_fixture::Builder city(dir + QStringLiteral("/city"), baseInp,
                                   QStringLiteral("city.gpkg"));
    QVector<Edit> edits = patch_fixture::pinnedDepths();
    edits += cityEdits();
    if (!city.save(edits) || city.commit(QStringLiteral("Imported the city network")).isEmpty())
        return failed(QStringLiteral("city"), city.error());
    f.city = city.project();
    return f;
}

} // namespace series_fixture

#endif // SERIES_FIXTURE_H
