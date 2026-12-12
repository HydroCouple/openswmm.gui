// GPL-3.0-or-later

/**
 * @file      particletrace_fixture.h
 * @brief     Synthetic 2D results file for the particle tracer tests.
 *
 * Mimics the engine's Default2DOutputPlugin layout for the datasets the tracer and
 * the 2D results layer read (mesh, time, depth, edge flux, Manning's n).
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#pragma once
#include <hdf5.h>
#include <QDir>
#include <QPointF>
#include <QString>
#include <cmath>
#include <cstring>
#include <vector>

namespace particletrace_fixture
{
inline void writeStringAttr(hid_t obj, const char *name, const char *value)
{
    hid_t type = H5Tcopy(H5T_C_S1);
    H5Tset_size(type, strlen(value) + 1);
    hid_t space = H5Screate(H5S_SCALAR);
    hid_t attr = H5Acreate2(obj, name, type, space, H5P_DEFAULT, H5P_DEFAULT);
    H5Awrite(attr, type, value);
    H5Aclose(attr);
    H5Sclose(space);
    H5Tclose(type);
}

template <typename T>
void writeDataset(hid_t file, const char *name, hid_t type, const std::vector<hsize_t> &dims,
                  const std::vector<T> &values)
{
    hid_t space = H5Screate_simple(int(dims.size()), dims.data(), nullptr);
    hid_t ds = H5Dcreate2(file, name, type, space, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
    H5Dwrite(ds, type, H5S_ALL, H5S_ALL, H5P_DEFAULT, values.data());
    H5Dclose(ds);
    H5Sclose(space);
}

struct Fixture {
    QString path;
    int nx = 0, ny = 0;
    std::vector<double> days;
};

/** @brief nx by ny square quads of side @p cell (m) from @p origin on a flat bed at @p bed (m)
 * (with @p bedRelief, m, a field of sine bumps about it: three waves east, two north, each count
 * times @p bedWaveScale), uniform flow @p u (m/s) with depth 1 m, @p frames frames @p stepSeconds
 * apart, open boundaries. Edge e of a cell joins v[(e+1)%4], v[(e+2)%4]. Written as @p dir /
 * @p name. */
inline Fixture writeResults(const QString &dir, const QString &name, int nx, int ny, QPointF u,
                            int frames, double stepSeconds, bool withEdgeFlux = true,
                            QPointF origin = QPointF(), double bed = 0.0, double cell = 1.0,
                            double bedRelief = 0.0, double bedWaveScale = 1.0)
{
    Fixture f;
    f.nx = nx;
    f.ny = ny;
    f.path = QDir(dir).filePath(name);
    hid_t file = H5Fcreate(f.path.toUtf8().constData(), H5F_ACC_TRUNC, H5P_DEFAULT, H5P_DEFAULT);
    Q_ASSERT(file >= 0);
    std::vector<double> x, y, z;
    for (int j = 0; j <= ny; ++j)
        for (int i = 0; i <= nx; ++i) {
            x.push_back(origin.x() + i * cell);
            y.push_back(origin.y() + j * cell);
            z.push_back(bed + bedRelief * std::sin(2.0 * M_PI * 3.0 * bedWaveScale * i / nx) *
                                  std::cos(2.0 * M_PI * 2.0 * bedWaveScale * j / ny));
        }
    const hsize_t nv = x.size(), nc = hsize_t(nx) * ny;
    writeDataset(file, "Mesh2_node_x", H5T_NATIVE_DOUBLE, {nv}, x);
    writeDataset(file, "Mesh2_node_y", H5T_NATIVE_DOUBLE, {nv}, y);
    writeDataset(file, "Mesh2_node_z", H5T_NATIVE_DOUBLE, {nv}, z);
    std::vector<int> nodes;
    std::vector<signed char> count(nc, 4);
    std::vector<float> flux(nc * 4, 0.f);
    const auto id = [nx](int i, int j) { return j * (nx + 1) + i; };
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
            const int v[4] = {id(i, j), id(i + 1, j), id(i + 1, j + 1), id(i, j + 1)};
            nodes.insert(nodes.end(), v, v + 4);
            const QPointF centroid(origin.x() + (i + .5) * cell, origin.y() + (j + .5) * cell);
            for (int e = 0; e < 4; ++e) {
                const QPointF a(x[size_t(v[(e + 1) % 4])], y[size_t(v[(e + 1) % 4])]),
                    b(x[size_t(v[(e + 2) % 4])], y[size_t(v[(e + 2) % 4])]);
                QPointF normal(b.y() - a.y(), -(b.x() - a.x()));
                if (QPointF::dotProduct(normal, (a + b) / 2 - centroid) < 0)
                    normal = -normal;
                flux[size_t((j * nx + i) * 4 + e)] = float(QPointF::dotProduct(u, normal));
            }
        }
    {
        hsize_t dims[2] = {nc, 4};
        hid_t space = H5Screate_simple(2, dims, nullptr);
        hid_t ds = H5Dcreate2(file, "Mesh2_face_nodes", H5T_NATIVE_INT, space, H5P_DEFAULT,
                              H5P_DEFAULT, H5P_DEFAULT);
        H5Dwrite(ds, H5T_NATIVE_INT, H5S_ALL, H5S_ALL, H5P_DEFAULT, nodes.data());
        writeStringAttr(ds, "start_index", "0");
        const int fill = -1;
        hid_t scalar = H5Screate(H5S_SCALAR);
        hid_t attr = H5Acreate2(ds, "_FillValue", H5T_NATIVE_INT, scalar, H5P_DEFAULT, H5P_DEFAULT);
        H5Awrite(attr, H5T_NATIVE_INT, &fill);
        H5Aclose(attr);
        H5Sclose(scalar);
        H5Dclose(ds);
        H5Sclose(space);
    }
    writeDataset(file, "Mesh2_face_nv", H5T_NATIVE_SCHAR, {nc}, count);
    for (int k = 0; k < frames; ++k)
        f.days.push_back(45000. + k * stepSeconds / 86400.);
    writeDataset(file, "time", H5T_NATIVE_DOUBLE, {hsize_t(frames)}, f.days);
    writeDataset(file, "Mesh2_face_depth", H5T_NATIVE_FLOAT, {hsize_t(frames), nc},
                 std::vector<float>(size_t(frames) * nc, 1.f));
    if (withEdgeFlux) {
        std::vector<float> all;
        for (int k = 0; k < frames; ++k)
            all.insert(all.end(), flux.begin(), flux.end());
        writeDataset(file, "Mesh2_edge_flux", H5T_NATIVE_FLOAT, {hsize_t(frames), nc, 4}, all);
    }
    writeDataset(file, "Mesh2_face_mannings_n", H5T_NATIVE_DOUBLE, {nc},
                 std::vector<double>(nc, .03));
    H5Fclose(file);
    return f;
}
} // namespace particletrace_fixture
