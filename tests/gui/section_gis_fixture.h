/**
 * @file      section_gis_fixture.h
 * @brief     Issue #19 — the GeoPackage the GIS boundary import tests read, built from text fixtures.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * section_geometry/cut_lines.geojson and section_geometry/section_shapes.geojson are the fixtures
 * (text, reviewable); sections.gpkg is written from them into the test's output folder, so no
 * binary file is kept in the repository.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_TESTS_SECTION_GIS_FIXTURE_H
#define OPENSWMMVIS_TESTS_SECTION_GIS_FIXTURE_H

#include <QDir>
#include <QFile>
#include <QString>

#include <gdal.h>
#include <gdal_utils.h>

namespace sectiongisfixture
{

/*! A fixture file under SWMMVIS_GUI_TEST_DATA/section_geometry. */
inline QString dataFile(const QString &name)
{
    return QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")))
        .filePath(QStringLiteral("section_geometry/") + name);
}

/*! Copy the layer of \p source into \p gpkg as \p layer; \p update adds to an existing file. */
inline bool translate(const QString &source, const QString &gpkg, const char *layer, bool update)
{
    GDALDatasetH src = GDALOpenEx(source.toUtf8().constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY,
                                  nullptr, nullptr, nullptr);
    if (!src)
        return false;
    const char *create[] = {"-f", "GPKG", "-nln", layer, nullptr};
    const char *append[] = {"-update", "-nln", layer, nullptr};
    GDALVectorTranslateOptions *options =
        GDALVectorTranslateOptionsNew(const_cast<char **>(update ? append : create), nullptr);
    int usageError = 0;
    GDALDatasetH out =
        GDALVectorTranslate(gpkg.toUtf8().constData(), nullptr, 1, &src, options, &usageError);
    GDALVectorTranslateOptionsFree(options);
    GDALClose(src);
    if (!out)
        return false;
    GDALClose(out);
    return usageError == 0;
}

/*! sections.gpkg in \p dir: layer cut_lines, then layer shapes. Empty when it cannot be built. */
inline QString buildSectionsGpkg(const QString &dir)
{
    GDALAllRegister();
    QDir().mkpath(dir);
    const QString gpkg = QDir(dir).filePath(QStringLiteral("sections.gpkg"));
    QFile::remove(gpkg);
    if (!translate(dataFile(QStringLiteral("cut_lines.geojson")), gpkg, "cut_lines", false) ||
        !translate(dataFile(QStringLiteral("section_shapes.geojson")), gpkg, "shapes", true))
        return QString();
    return gpkg;
}

} // namespace sectiongisfixture

#endif // OPENSWMMVIS_TESTS_SECTION_GIS_FIXTURE_H
