/**
 * @file      test_mesh2drefinementlevel.cpp
 * @brief     G′2 of the 2D AMR program: the "Refinement level" scalar of an AMR DYNAMIC run.
 *
 * Under `[2D_OPTIONS] AMR DYNAMIC` the engine writes `Mesh2_face_level` [time, face] int8: the
 * tree level of the run cell holding each authored cell, -(level+1) for a green half of a coarse
 * leaf. The saved-results reader lists it; the GUI derives "Surface — Refinement level" from it,
 * reading a green half back as its level. A file without the dataset lists nothing new.
 * Fixtures are written under tests/output/amr_g2_2026-12-20 for review. With
 * SWMMVIS_AMR_LEVEL_H5 naming an engine results file, the last case reads that run.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "io/mesh2dderivedvariables.h"
#include "io/mesh2dh5reader.h"
#include <hdf5.h>
#include <QDir>
#include <QFileInfo>
#include <QtTest>
#include <algorithm>
#include <cstdint>
#include <cstring>

using namespace openswmmvis::io;
using S = Mesh2DValueStatus;
using V = Mesh2DResultVariable;

namespace
{
const QString kRoot = QStringLiteral(SWMMVIS_AMR_G2_OUTPUT);
const QString kLevel = QStringLiteral("derived:amr_refinement_level");
const QString kLevelInput = QStringLiteral("surface:Mesh2_face_level");

/** @brief Write a row-major double dataset with a "units" attribute. */
void writeDoubles(hid_t file, const char *name, const std::vector<hsize_t> &dims,
                  const std::vector<double> &values, const char *units)
{
    hid_t space = H5Screate_simple(int(dims.size()), dims.data(), nullptr);
    hid_t data =
        H5Dcreate2(file, name, H5T_NATIVE_DOUBLE, space, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
    H5Dwrite(data, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, values.data());
    hid_t type = H5Tcopy(H5T_C_S1);
    H5Tset_size(type, std::strlen(units) + 1);
    hid_t scalar = H5Screate(H5S_SCALAR);
    hid_t attr = H5Acreate2(data, "units", type, scalar, H5P_DEFAULT, H5P_DEFAULT);
    H5Awrite(attr, type, units);
    H5Aclose(attr);
    H5Sclose(scalar);
    H5Tclose(type);
    H5Dclose(data);
    H5Sclose(space);
}

/**
 * @brief Four triangles and two reports of depth; with @p levels, the engine's
 *   `Mesh2_face_level` [2, 4] int8 with its attributes.
 * @return Absolute path of the written fixture.
 */
QString writeFixture(const QString &name, const std::vector<std::int8_t> &levels)
{
    const QString path = kRoot + "/" + name;
    hid_t f = H5Fcreate(path.toUtf8().constData(), H5F_ACC_TRUNC, H5P_DEFAULT, H5P_DEFAULT);
    writeDoubles(f, "Mesh2_node_x", {6}, {500000, 500001, 500002, 500002, 500001, 500000}, "m");
    writeDoubles(f, "Mesh2_node_y", {6}, {4500000, 4500000, 4500000, 4500001, 4500001, 4500001},
                 "m");
    writeDoubles(f, "Mesh2_node_z", {6}, std::vector<double>(6, 10.0), "m");
    {
        const int conn[12] = {0, 1, 4, 0, 4, 5, 1, 2, 3, 1, 3, 4};
        const hsize_t dims[2] = {4, 3};
        hid_t space = H5Screate_simple(2, dims, nullptr);
        hid_t data = H5Dcreate2(f, "Mesh2_face_nodes", H5T_NATIVE_INT, space, H5P_DEFAULT,
                                H5P_DEFAULT, H5P_DEFAULT);
        H5Dwrite(data, H5T_NATIVE_INT, H5S_ALL, H5S_ALL, H5P_DEFAULT, conn);
        H5Dclose(data);
        H5Sclose(space);
    }
    writeDoubles(f, "time", {2}, {46023.0, 46023.0 + 300.0 / 86400.0},
                 "days since 1899-12-30 00:00:00");
    writeDoubles(f, "Mesh2_face_depth", {2, 4}, {0, .1, 0, .2, 0, .1, .3, .2}, "m");
    writeDoubles(f, "Mesh2_face_z", {4}, {10.0, 10.0, 10.0, 10.0}, "m");
    if (!levels.empty()) {
        const hsize_t dims[2] = {2, 4};
        hid_t space = H5Screate_simple(2, dims, nullptr);
        hid_t data = H5Dcreate2(f, "Mesh2_face_level", H5T_NATIVE_INT8, space, H5P_DEFAULT,
                                H5P_DEFAULT, H5P_DEFAULT);
        H5Dwrite(data, H5T_NATIVE_INT8, H5S_ALL, H5S_ALL, H5P_DEFAULT, levels.data());
        const auto writeText = [data](const char *attrName, const char *text) {
            hid_t type = H5Tcopy(H5T_C_S1);
            H5Tset_size(type, std::strlen(text) + 1);
            hid_t scalar = H5Screate(H5S_SCALAR);
            hid_t attr = H5Acreate2(data, attrName, type, scalar, H5P_DEFAULT, H5P_DEFAULT);
            H5Awrite(attr, type, text);
            H5Aclose(attr);
            H5Sclose(scalar);
            H5Tclose(type);
        };
        writeText("long_name", "AMR level of the run cell holding the face; -(level+1) for a "
                               "green half of a coarse leaf");
        writeText("units", "1");
        H5Dclose(data);
        H5Sclose(space);
    }
    H5Fclose(f);
    return path;
}

/** @return The reader's catalog with the GUI's derived variables appended. */
QVector<V> catalogOf(const Mesh2DH5Reader &reader)
{
    const auto native = reader.faceVariables();
    return native + derivedResultVariables(native);
}

/** @return The catalog entry with @p key, or an empty descriptor. */
V byKey(const QVector<V> &catalog, const QString &key)
{
    for (const auto &v : catalog)
        if (v.key() == key)
            return v;
    return {};
}

/** @brief Read @p v at @p time through the reader, deriving when @p v is derived. */
bool readAt(const Mesh2DH5Reader &reader, const V &v, int time, std::vector<float> &values,
            std::vector<S> &status)
{
    const Mesh2DFaceVariableReader native =
        [&reader](const V &input, int t, std::vector<float> &out, std::vector<S> &flags) {
            return reader.readFaceVariableAt(input, t, out, flags);
        };
    return v.derived ? readDerivedVariableAt(v, time, native, values, status)
                     : native(v, time, values, status);
}
} // namespace

class TestMesh2DRefinementLevel : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase() { QVERIFY(QDir().mkpath(kRoot)); }

    /**
     * @brief A run with `Mesh2_face_level` lists "Refinement level"; a green half's -(level+1)
     * reads back as its level, every report, dry cells included.
     */
    void levelDatasetGivesTheRefinementLevel()
    {
        Mesh2DH5Reader reader;
        QVERIFY(reader.open(
            writeFixture("refinement_level.2d.h5", {2, 2, -1, 0, /* report 1 */ 1, -2, 2, -3})));
        const auto catalog = catalogOf(reader);
        const V level = byKey(catalog, kLevel), raw = byKey(catalog, kLevelInput);
        QVERIFY(level.derived);
        QCOMPARE(level.label, QStringLiteral("Surface — Refinement level (derived)"));
        QCOMPARE(level.units, QStringLiteral("1"));
        QVERIFY(level.unitsKnown);
        QCOMPARE(level.domain, V::Domain::Surface);
        QCOMPARE(level.temporal, V::Temporal::Reported);
        QCOMPARE(level.frameCount, 2);
        QCOMPARE(level.derivedFrom, QStringList{kLevelInput});
        QVERIFY(!raw.derived); // the stored code stays listed as written
        std::vector<float> values;
        std::vector<S> status;
        QVERIFY(readAt(reader, raw, 0, values, status));
        QCOMPARE(values, (std::vector<float>{2.f, 2.f, -1.f, 0.f}));
        QVERIFY(readAt(reader, level, 0, values, status));
        QCOMPARE(values, (std::vector<float>{2.f, 2.f, 0.f, 0.f}));
        QCOMPARE(status, std::vector<S>(4, S::Valid)); // cells 0 and 2 are dry
        QVERIFY(readAt(reader, level, 1, values, status));
        QCOMPARE(values, (std::vector<float>{1.f, 1.f, 2.f, 2.f}));
        QCOMPARE(status, std::vector<S>(4, S::Valid));
    }

    /** @brief Without `Mesh2_face_level` the catalog is the level run's, minus both rows. */
    void absentLevelDatasetChangesNothing()
    {
        Mesh2DH5Reader withoutLevels, withLevels;
        QVERIFY(withoutLevels.open(writeFixture("refinement_level_absent.2d.h5", {})));
        QVERIFY(withLevels.open(
            writeFixture("refinement_level_present.2d.h5", std::vector<std::int8_t>(8, 0))));
        QStringList keysWithout, keysWith;
        for (const auto &v : catalogOf(withoutLevels))
            keysWithout << v.key();
        for (const auto &v : catalogOf(withLevels))
            if (v.key() != kLevel && v.key() != kLevelInput)
                keysWith << v.key();
        QVERIFY(!keysWithout.isEmpty());
        QVERIFY(!keysWithout.contains(kLevel));
        QCOMPARE(keysWithout, keysWith);
    }

    /**
     * @brief Opt-in: an engine AMR DYNAMIC results file (SWMMVIS_AMR_LEVEL_H5). Every report's
     * level is the stored code with green halves read back, and lies in [0, largest level].
     */
    void engineRunGivesLevelsInTheTree()
    {
        const QString path = qEnvironmentVariable("SWMMVIS_AMR_LEVEL_H5");
        if (path.isEmpty())
            QSKIP("SWMMVIS_AMR_LEVEL_H5 names no engine results file");
        QVERIFY2(QFileInfo::exists(path), qPrintable(path));
        Mesh2DH5Reader reader;
        QVERIFY(reader.open(path));
        const auto catalog = catalogOf(reader);
        const V level = byKey(catalog, kLevel), raw = byKey(catalog, kLevelInput);
        QVERIFY(level.derived);
        QCOMPARE(level.frameCount, reader.timeCount());
        std::vector<float> codes, values;
        std::vector<S> codeStatus, status;
        int greenHalves = 0, largest = 0;
        for (int t = 0; t < reader.timeCount(); ++t) {
            QVERIFY(readAt(reader, raw, t, codes, codeStatus));
            QVERIFY(readAt(reader, level, t, values, status));
            QCOMPARE(int(values.size()), reader.cellCount());
            for (size_t c = 0; c < values.size(); ++c) {
                QCOMPARE(status[c], S::Valid);
                QCOMPARE(values[c], codes[c] < 0 ? -codes[c] - 1 : codes[c]);
                QVERIFY(values[c] >= 0.f);
                greenHalves += codes[c] < 0;
                largest = std::max(largest, int(values[c]));
            }
        }
        qInfo("[AMR-G2] %s: %d reports x %d cells, largest level %d, %d green-half readings",
              qPrintable(QFileInfo(path).fileName()), reader.timeCount(), reader.cellCount(),
              largest, greenHalves);
    }
};

QTEST_GUILESS_MAIN(TestMesh2DRefinementLevel)
#include "test_mesh2drefinementlevel.moc"
