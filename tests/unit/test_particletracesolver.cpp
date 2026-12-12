// GPL-3.0-or-later

/**
 * @file      test_particletracesolver.cpp
 * @brief     Analytic checks of the particle tracer's mesh, field and advection.
 *
 * Evidence (trajectory and basin CSVs) is written under
 * PARTICLE_TRACE_TEST_OUTPUT so a reviewer can plot it.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "output/particletracerun.h"
#include "output/particletracesolver.h"
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>
#include <QTextStream>
#include <QtConcurrent/QtConcurrent>
#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <numeric>

using namespace openswmmvis::particles;

namespace
{
struct Grid {
    std::vector<double> vx, vy;
    std::vector<std::array<int, 4>> cells;
    std::vector<std::array<int, 3>> triangles;
    std::vector<int> faceMap;
    TracerMesh mesh;
};

/** @brief nx by ny rectangular mesh over [0,L]x[0,W]; quads, or two triangle cells each. */
Grid makeGrid(int nx, int ny, double L, double W, bool triangleCells)
{
    Grid g;
    for (int j = 0; j <= ny; ++j)
        for (int i = 0; i <= nx; ++i) {
            g.vx.push_back(L * i / nx);
            g.vy.push_back(W * j / ny);
        }
    const auto id = [nx](int i, int j) { return j * (nx + 1) + i; };
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
            const int a = id(i, j), b = id(i + 1, j), c = id(i + 1, j + 1), d = id(i, j + 1);
            if (triangleCells) {
                g.cells.push_back({a, b, c, -1});
                g.triangles.push_back({a, b, c});
                g.faceMap.push_back(int(g.cells.size()) - 1);
                g.cells.push_back({a, c, d, -1});
                g.triangles.push_back({a, c, d});
                g.faceMap.push_back(int(g.cells.size()) - 1);
            } else {
                g.cells.push_back({a, b, c, d});
                g.triangles.push_back({a, b, c});
                g.faceMap.push_back(int(g.cells.size()) - 1);
                g.triangles.push_back({a, c, d});
                g.faceMap.push_back(int(g.cells.size()) - 1);
            }
        }
    QString error;
    const bool ok = TracerMesh::build(g.vx, g.vy, g.cells, g.triangles, g.faceMap, g.mesh, &error);
    if (!ok)
        qFatal("mesh build failed: %s", qPrintable(error));
    return g;
}

/** @brief Frame with uniform depth and edge fluxes from a velocity field (midpoint rule,
 * exact for affine velocity). Boundary edges are closed unless @p openBoundary. */
TracerFrame analyticFrame(const Grid &g, double time, double depth,
                          const std::function<QPointF(QPointF)> &velocity, bool openBoundary)
{
    TracerFrame f;
    f.time = time;
    f.depth.assign(g.cells.size(), float(depth));
    f.edgeFlux.assign(g.cells.size() * TracerMesh::kEdgeStride, 0.f);
    // Count edge incidences to recognize boundary edges.
    std::map<std::pair<int, int>, int> incidence;
    for (const auto &c : g.cells) {
        const int n = c[3] < 0 ? 3 : 4;
        for (int e = 0; e < n; ++e)
            ++incidence[std::minmax(c[(e + 1) % n], c[(e + 2) % n])];
    }
    for (size_t ci = 0; ci < g.cells.size(); ++ci) {
        const auto &c = g.cells[ci];
        const int n = c[3] < 0 ? 3 : 4;
        QPointF centroid;
        for (int k = 0; k < n; ++k)
            centroid += QPointF(g.vx[size_t(c[k])], g.vy[size_t(c[k])]) / n;
        for (int e = 0; e < n; ++e) {
            const int p = c[(e + 1) % n], q = c[(e + 2) % n];
            if (!openBoundary && incidence[std::minmax(p, q)] == 1)
                continue;
            const QPointF a(g.vx[size_t(p)], g.vy[size_t(p)]), b(g.vx[size_t(q)], g.vy[size_t(q)]);
            const QPointF edge = b - a;
            QPointF normal(edge.y(), -edge.x());
            if (QPointF::dotProduct(normal, (a + b) / 2 - centroid) < 0)
                normal = -normal;
            const QPointF u = velocity((a + b) / 2);
            f.edgeFlux[ci * TracerMesh::kEdgeStride + size_t(e)] =
                float(depth * QPointF::dotProduct(u, normal));
        }
    }
    return f;
}

QString outputDir(const char *topic = "advection")
{
    const QString dir = QStringLiteral(PARTICLE_TRACE_TEST_OUTPUT) + "/" + topic;
    QDir().mkpath(dir);
    return dir;
}

void writeJson(const QString &path, const QJsonObject &object)
{
    QFile file(path);
    if (file.open(QIODevice::WriteOnly | QIODevice::Text))
        file.write(QJsonDocument(object).toJson());
}

struct Moments {
    QPointF mean;
    double varX = 0, varY = 0, cov = 0;
};
Moments moments(const std::vector<QPointF> &points)
{
    Moments m;
    for (const auto &p : points)
        m.mean += p / double(points.size());
    for (const auto &p : points) {
        const QPointF d = p - m.mean;
        m.varX += d.x() * d.x();
        m.varY += d.y() * d.y();
        m.cov += d.x() * d.y();
    }
    m.varX /= double(points.size() - 1);
    m.varY /= double(points.size() - 1);
    m.cov /= double(points.size() - 1);
    return m;
}
} // namespace

class ParticleTraceSolverTest : public QObject
{
    Q_OBJECT
private slots:
    void uniformFlowIsExact_data()
    {
        QTest::addColumn<bool>("triangleCells");
        QTest::newRow("quads") << false;
        QTest::newRow("triangles") << true;
    }
    /** Uniform flow: RT0 reproduces a constant discharge exactly, so the particle
     * must land on the analytic position to floating-point precision. */
    void uniformFlowIsExact()
    {
        QFETCH(bool, triangleCells);
        const auto g = makeGrid(20, 10, 20, 10, triangleCells);
        const QPointF u(.5, .2);
        const auto frame = analyticFrame(g, 0, 1, [u](QPointF) { return u; }, true);
        TracerField field;
        field.set(g.mesh, frame, frame, 0, .001);
        const QPointF start(1.3, 2.7);
        const int tri = g.mesh.locate(start);
        QVERIFY(tri >= 0);
        QCOMPARE(g.mesh.triangleCell[size_t(tri)],
                 triangleCells ? 2 * (2 * 20 + 1) + 1 : 2 * 20 + 1);
        QFile csv(outputDir() + (triangleCells ? "/uniform_triangles.csv" : "/uniform_quads.csv"));
        QVERIFY(csv.open(QIODevice::WriteOnly | QIODevice::Text));
        QTextStream out(&csv);
        out << "t,x,y,x_exact,y_exact,triangle\n";
        TracerWalk w;
        w.triangle = tri;
        w.position = start;
        for (int s = 1; s <= 20; ++s) {
            w = advect(g.mesh, field, w.triangle, w.position, 1.);
            QCOMPARE(int(w.fate), int(TracerFate::Moving));
            const QPointF exact = start + u * s;
            out << s << ',' << w.position.x() << ',' << w.position.y() << ',' << exact.x() << ','
                << exact.y() << ',' << w.triangle << '\n';
            // Fluxes are float32 in the frame (as in the results file): 0.2 m/s
            // carries a 1.5e-8 relative rounding, so the bound is 1e-6 relative.
            QVERIFY2(std::hypot(w.position.x() - exact.x(), w.position.y() - exact.y()) <
                         1e-6 * std::hypot(exact.x(), exact.y()),
                     qPrintable(QString("step %1: (%2,%3) vs (%4,%5)")
                                    .arg(s)
                                    .arg(w.position.x())
                                    .arg(w.position.y())
                                    .arg(exact.x())
                                    .arg(exact.y())));
            QCOMPARE(g.mesh.locate(w.position) >= 0, true);
        }
        QVERIFY(w.crossings > 0);
    }

    /** The same uniform flow on quads and on their triangle split gives the same path. */
    void quadAndTriangleMeshesAgree()
    {
        const auto quads = makeGrid(12, 6, 12, 6, false);
        const auto tris = makeGrid(12, 6, 12, 6, true);
        const QPointF u(.7, .3);
        const auto fq = analyticFrame(quads, 0, .8, [u](QPointF) { return u; }, true);
        const auto ft = analyticFrame(tris, 0, .8, [u](QPointF) { return u; }, true);
        TracerField a, b;
        a.set(quads.mesh, fq, fq, 0, .001);
        b.set(tris.mesh, ft, ft, 0, .001);
        const QPointF start(.4, 1.1);
        const auto wa = advect(quads.mesh, a, quads.mesh.locate(start), start, 10);
        const auto wb = advect(tris.mesh, b, tris.mesh.locate(start), start, 10);
        // Both meshes see the same float32 fluxes, but a triangle cell's diagonal
        // is stored while a quad's is derived, so they differ at float precision.
        QVERIFY(std::hypot(wa.position.x() - wb.position.x(), wa.position.y() - wb.position.y()) <
                1e-6);
    }

    /** Closed basin: every boundary flux is zero, so no particle may leave in 10^4 steps. */
    void closedBasinKeepsEveryParticle()
    {
        const auto g = makeGrid(16, 16, 16, 16, false);
        const QPointF center(8, 8);
        const auto vortex = [center](QPointF p) {
            return QPointF(-(p.y() - center.y()), p.x() - center.x()) * .1;
        };
        const auto frame = analyticFrame(g, 0, 1, vortex, false);
        TracerField field;
        field.set(g.mesh, frame, frame, 0, .001);
        QFile csv(outputDir() + "/basin_final.csv");
        QVERIFY(csv.open(QIODevice::WriteOnly | QIODevice::Text));
        QTextStream out(&csv);
        out << "id,x0,y0,x,y,fate,reflections\n";
        int moving = 0;
        for (int i = 0; i < 400; ++i) {
            // Deterministic lattice of seeds, inset from the walls.
            const QPointF start(.5 + 15 * ((i % 20) / 19.), .5 + 15 * ((i / 20) / 19.));
            int tri = g.mesh.locate(start);
            QVERIFY(tri >= 0);
            TracerWalk w;
            w.triangle = tri;
            w.position = start;
            for (int step = 0; step < 25; ++step) {
                w = advect(g.mesh, field, w.triangle, w.position, 4.);
                QVERIFY2(w.fate != TracerFate::ExitedBoundary, "particle left a closed basin");
            }
            moving += w.fate == TracerFate::Moving;
            const auto weights = g.mesh.weights(w.triangle, w.position);
            QVERIFY(*std::min_element(weights.begin(), weights.end()) >= -1e-9);
            QVERIFY(w.position.x() >= -1e-9 && w.position.x() <= 16 + 1e-9);
            QVERIFY(w.position.y() >= -1e-9 && w.position.y() <= 16 + 1e-9);
            out << i << ',' << start.x() << ',' << start.y() << ',' << w.position.x() << ','
                << w.position.y() << ',' << int(w.fate) << ',' << w.reflections << '\n';
        }
        QVERIFY(moving > 300);
    }

    /** Open downstream boundary: the particle leaves through a boundary edge with outflow. */
    void outflowBoundaryExits()
    {
        const auto g = makeGrid(10, 4, 10, 4, false);
        const QPointF u(1, 0);
        const auto frame = analyticFrame(g, 0, 1, [u](QPointF) { return u; }, true);
        TracerField field;
        field.set(g.mesh, frame, frame, 0, .001);
        const QPointF start(8.5, 2.2);
        const auto w = advect(g.mesh, field, g.mesh.locate(start), start, 5);
        QCOMPARE(int(w.fate), int(TracerFate::ExitedBoundary));
        QVERIFY(std::abs(w.position.x() - 10) < 1e-9);
        QVERIFY(w.exitTriangle >= 0 && w.exitEdge >= 0);
        QCOMPARE(g.mesh.display->neighbors[size_t(w.exitTriangle)][size_t(w.exitEdge)], -1);
        QVERIFY(field.edgeFlux(w.exitTriangle, w.exitEdge) > 0);
    }

    /** Linear blending between frames. */
    void fieldBlendsFrames()
    {
        const auto g = makeGrid(4, 2, 4, 2, false);
        const auto a = analyticFrame(g, 0, 1, [](QPointF) { return QPointF(1, 0); }, true);
        const auto b = analyticFrame(g, 100, 2, [](QPointF) { return QPointF(3, 0); }, true);
        TracerField field;
        field.set(g.mesh, a, b, 50, .001);
        const QPointF p(1.5, .5);
        const int tri = g.mesh.locate(p);
        const auto w = g.mesh.weights(tri, p);
        // Discharge blends to (1*1 + 2*3)/2 = 3.5; depth to 1.5.
        QVERIFY(std::abs(field.discharge(tri, w).x() - 3.5) < 1e-9);
        QVERIFY(std::abs(field.depth(tri, w) - 1.5) < 1e-9);
        QVERIFY(std::abs(field.velocity(tri, w).x() - 3.5 / 1.5) < 1e-9);
    }

    /** A dry cell is a wall: the particle never enters it and is not lost. */
    void dryCellReflects()
    {
        const auto g = makeGrid(10, 2, 10, 2, false);
        auto frame = analyticFrame(g, 0, 1, [](QPointF) { return QPointF(1, 0); }, true);
        for (int j = 0; j < 2; ++j)
            frame.depth[size_t(j * 10 + 5)] = 0; // column x in [5,6] dry
        TracerField field;
        field.set(g.mesh, frame, frame, 0, .001);
        const QPointF start(3.5, .5);
        TracerWalk w;
        w.triangle = g.mesh.locate(start);
        w.position = start;
        for (int s = 0; s < 10; ++s) {
            w = advect(g.mesh, field, w.triangle, w.position, 1.);
            QVERIFY(w.fate != TracerFate::ExitedBoundary);
            QVERIFY(field.wet(w.triangle));
            QVERIFY(w.position.x() <= 5 + 1e-9);
        }
    }

    // ---- Phase 2: dispersion -------------------------------------------------

    /** Still water, constant isotropic D: the cloud's variance per axis is 2 D t. */
    void pureDiffusionVariance()
    {
        const auto g = makeGrid(60, 60, 60, 60, false);
        const auto frame = analyticFrame(g, 0, 1, [](QPointF) { return QPointF(); }, false);
        DispersionModel model;
        model.longitudinal = model.transverse = .01;
        TracerField field;
        field.set(g.mesh, frame, frame, 0, .001, model);
        const QPointF start(30.3, 30.6);
        const int tri = g.mesh.locate(start);
        QVERIFY(tri >= 0);
        QVERIFY(std::abs(field.dispersion(tri, g.mesh.weights(tri, start)).xx - .01) < 1e-12);
        QVERIFY(std::hypot(field.drift(tri, g.mesh.weights(tri, start)).x(),
                           field.drift(tri, g.mesh.weights(tri, start)).y()) < 1e-12);
        const int n = 100000;
        const double T = 100;
        std::vector<QPointF> final(static_cast<size_t>(n));
        for (int i = 0; i < n; ++i) {
            TracerRng rng{7, quint64(i), 0};
            const auto w = transport(g.mesh, field, tri, start, T, rng);
            QCOMPARE(int(w.fate), int(TracerFate::Moving));
            final[size_t(i)] = w.position;
        }
        const auto m = moments(final);
        const double expected = 2 * .01 * T;
        QJsonObject summary{{"n", n},
                            {"expected_variance", expected},
                            {"var_x", m.varX},
                            {"var_y", m.varY},
                            {"cov", m.cov},
                            {"mean_x", m.mean.x() - start.x()},
                            {"mean_y", m.mean.y() - start.y()}};
        writeJson(outputDir("dispersion") + "/pure_diffusion.json", summary);
        QVERIFY2(std::abs(m.varX / expected - 1) < .02, qPrintable(QString::number(m.varX)));
        QVERIFY2(std::abs(m.varY / expected - 1) < .02, qPrintable(QString::number(m.varY)));
        QVERIFY(std::abs(m.cov) < .02 * expected);
        // Standard error of the mean is sqrt(2Dt/n) = 0.0045 m.
        QVERIFY(std::hypot(m.mean.x() - start.x(), m.mean.y() - start.y()) < .03);
    }

    /** Uniform flow at 30 degrees with D_L != D_T: the pulse is the advected Gaussian with
     * variances 2 D_L t along the flow and 2 D_T t across it. */
    void anisotropicPulseMatchesGaussian()
    {
        const auto g = makeGrid(100, 100, 100, 100, false);
        const double angle = M_PI / 6, speed = .3;
        const QPointF u(speed * std::cos(angle), speed * std::sin(angle));
        const auto frame = analyticFrame(g, 0, 1, [u](QPointF) { return u; }, true);
        DispersionModel model;
        model.longitudinal = .02;
        model.transverse = .005;
        TracerField field;
        field.set(g.mesh, frame, frame, 0, .001, model);
        const QPointF start(25.2, 25.4);
        const int tri = g.mesh.locate(start);
        const auto D = field.dispersion(tri, g.mesh.weights(tri, start));
        // Rotated tensor: D_T I + (D_L - D_T) u u^T.
        QVERIFY(std::abs(D.xx - (.005 + .015 * std::cos(angle) * std::cos(angle))) < 1e-6);
        QVERIFY(std::abs(D.xy - .015 * std::cos(angle) * std::sin(angle)) < 1e-6);
        const int n = 50000;
        const double T = 100;
        std::vector<QPointF> along(static_cast<size_t>(n));
        QFile csv(outputDir("dispersion") + "/anisotropic_pulse_sample.csv");
        QVERIFY(csv.open(QIODevice::WriteOnly | QIODevice::Text));
        QTextStream out(&csv);
        out << "x,y\n";
        const QPointF axis(std::cos(angle), std::sin(angle)),
            normal(-std::sin(angle), std::cos(angle));
        for (int i = 0; i < n; ++i) {
            TracerRng rng{11, quint64(i), 0};
            const auto w = transport(g.mesh, field, tri, start, T, rng);
            QCOMPARE(int(w.fate), int(TracerFate::Moving));
            const QPointF d = w.position - start;
            along[size_t(i)] = {QPointF::dotProduct(d, axis), QPointF::dotProduct(d, normal)};
            if (i < 5000)
                out << w.position.x() << ',' << w.position.y() << '\n';
        }
        const auto m = moments(along);
        const double varL = 2 * .02 * T, varT = 2 * .005 * T;
        int insideOneSigma = 0;
        for (const auto &p : along) {
            const double a = p.x() - speed * T, b = p.y();
            insideOneSigma += a * a / varL + b * b / varT <= 1;
        }
        const double fraction = double(insideOneSigma) / n, expectedFraction = 1 - std::exp(-.5);
        writeJson(outputDir("dispersion") + "/anisotropic_pulse.json",
                  QJsonObject{{"n", n},
                              {"mean_along", m.mean.x()},
                              {"expected_mean_along", speed * T},
                              {"mean_across", m.mean.y()},
                              {"var_along", m.varX},
                              {"expected_var_along", varL},
                              {"var_across", m.varY},
                              {"expected_var_across", varT},
                              {"cov", m.cov},
                              {"one_sigma_fraction", fraction},
                              {"expected_one_sigma_fraction", expectedFraction}});
        // Standard errors: mean sqrt(var/n) <= 0.009 m; variance sqrt(2/n) = 0.63 %.
        QVERIFY2(std::abs(m.mean.x() - speed * T) < .05, qPrintable(QString::number(m.mean.x())));
        QVERIFY2(std::abs(m.mean.y()) < .03, qPrintable(QString::number(m.mean.y())));
        QVERIFY2(std::abs(m.varX / varL - 1) < .03, qPrintable(QString::number(m.varX)));
        QVERIFY2(std::abs(m.varY / varT - 1) < .03, qPrintable(QString::number(m.varY)));
        QVERIFY(std::abs(m.cov) < .03 * std::sqrt(varL * varT));
        QVERIFY2(std::abs(fraction - expectedFraction) < .01,
                 qPrintable(QString::number(fraction)));
    }

    /** Still water over a sloping bed with constant D: the well-mixed state (uniform
     * concentration, particles per area proportional to depth) must persist. Without the
     * Ito drift the cloud would relax toward uniform density per area instead. */
    void wellMixedOnSlopingDepth()
    {
        const int nx = 10, ny = 10;
        const auto g = makeGrid(nx, ny, nx, ny, false);
        auto frame = analyticFrame(g, 0, 1, [](QPointF) { return QPointF(); }, false);
        std::vector<double> cellDepth(g.cells.size());
        for (int j = 0; j < ny; ++j)
            for (int i = 0; i < nx; ++i) {
                cellDepth[size_t(j * nx + i)] = .5 + .2 * i;
                frame.depth[size_t(j * nx + i)] = float(cellDepth[size_t(j * nx + i)]);
            }
        DispersionModel model;
        model.longitudinal = model.transverse = .05;
        TracerField field;
        field.set(g.mesh, frame, frame, 0, .001, model);
        // Drift in the interior is D (dh/dx) / h.
        {
            const QPointF p(4.5, 4.5);
            const int tri = g.mesh.locate(p);
            const auto w = g.mesh.weights(tri, p);
            const double h = field.depth(tri, w);
            QVERIFY(std::abs(field.drift(tri, w).x() - .05 * .2 / h) < 1e-9);
            QVERIFY(std::abs(field.drift(tri, w).y()) < 1e-12);
        }
        // Seed in proportion to cell volume h A (A = 1).
        const int n = 20000;
        std::vector<double> cumulative(cellDepth.size());
        std::partial_sum(cellDepth.begin(), cellDepth.end(), cumulative.begin());
        const double total = cumulative.back();
        std::vector<int> counts(g.cells.size(), 0), uniformCounts(g.cells.size(), 0);
        for (int i = 0; i < n; ++i) {
            TracerRng rng{23, quint64(i), 0};
            const double pick = rng.uniform() * total;
            const int cell = int(std::lower_bound(cumulative.begin(), cumulative.end(), pick) -
                                 cumulative.begin());
            const QPointF start(cell % nx + rng.uniform(), cell / nx + rng.uniform());
            const int tri = g.mesh.locate(start);
            QVERIFY(tri >= 0);
            const auto w = transport(g.mesh, field, tri, start, 400, rng);
            QVERIFY(w.fate != TracerFate::ExitedBoundary);
            ++counts[size_t(g.mesh.triangleCell[size_t(w.triangle)])];
        }
        double chiMixed = 0, chiUniform = 0;
        QFile csv(outputDir("dispersion") + "/well_mixed_counts.csv");
        QVERIFY(csv.open(QIODevice::WriteOnly | QIODevice::Text));
        QTextStream out(&csv);
        out << "cell,depth,count,expected_mixed,expected_uniform\n";
        for (size_t c = 0; c < counts.size(); ++c) {
            const double mixed = n * cellDepth[c] / total,
                         uniform = double(n) / double(counts.size());
            chiMixed += (counts[c] - mixed) * (counts[c] - mixed) / mixed;
            chiUniform += (counts[c] - uniform) * (counts[c] - uniform) / uniform;
            out << c << ',' << cellDepth[c] << ',' << counts[c] << ',' << mixed << ',' << uniform
                << '\n';
        }
        writeJson(outputDir("dispersion") + "/well_mixed.json",
                  QJsonObject{{"n", n},
                              {"cells", int(counts.size())},
                              {"chi2_well_mixed", chiMixed},
                              {"chi2_uniform_per_area", chiUniform}});
        // 99 degrees of freedom: mean 99, standard deviation 14.
        QVERIFY2(chiMixed < 160, qPrintable(QString::number(chiMixed)));
        QVERIFY2(chiUniform > 400, qPrintable(QString::number(chiUniform)));
    }

    /** The random stream is keyed by particle, so chunked parallel runs match a serial run. */
    void sameSeedIsThreadIndependent()
    {
        const auto g = makeGrid(40, 40, 40, 40, false);
        const QPointF u(.2, .1);
        const auto frame = analyticFrame(g, 0, 1, [u](QPointF) { return u; }, true);
        DispersionModel model;
        model.longitudinal = .02;
        model.transverse = .01;
        TracerField field;
        field.set(g.mesh, frame, frame, 0, .001, model);
        const QPointF start(10.5, 20.5);
        const int tri = g.mesh.locate(start);
        const int n = 2000;
        const auto run = [&](int i) {
            TracerRng rng{99, quint64(i), 0};
            return transport(g.mesh, field, tri, start, 30, rng).position;
        };
        std::vector<QPointF> serial(static_cast<size_t>(n));
        for (int i = 0; i < n; ++i)
            serial[size_t(i)] = run(i);
        std::vector<int> ids(static_cast<size_t>(n));
        std::iota(ids.begin(), ids.end(), 0);
        std::reverse(ids.begin(), ids.end()); // a different order as well as different threads
        QThreadPool pool;
        pool.setMaxThreadCount(8);
        const auto parallel = QtConcurrent::blockingMapped(&pool, ids, run);
        for (int i = 0; i < n; ++i) {
            QCOMPARE(parallel[i].x(), serial[size_t(n - 1 - i)].x());
            QCOMPARE(parallel[i].y(), serial[size_t(n - 1 - i)].y());
        }
    }

    /** Elder, Fischer and eddy-viscosity sources produce the documented coefficients. */
    void elderAndEddyViscositySources()
    {
        auto g = makeGrid(8, 4, 8, 4, false);
        const double h = 2, speed = 1, manning = .03;
        auto frame = analyticFrame(g, 0, h, [speed](QPointF) { return QPointF(speed, 0); }, true);
        g.mesh.manningN.assign(g.cells.size(), float(manning));
        DispersionModel elder;
        elder.source = DispersionSource::Elder;
        TracerField field;
        field.set(g.mesh, frame, frame, 0, .001, elder);
        const QPointF p(4.5, 2.5);
        const int tri = g.mesh.locate(p);
        const auto w = g.mesh.weights(tri, p);
        const double shear = std::sqrt(9.80665) * manning * speed / std::pow(h, 1. / 6.);
        auto D = field.dispersion(tri, w);
        QVERIFY2(std::abs(D.xx - 5.93 * shear * h) < 1e-6, qPrintable(QString::number(D.xx)));
        QVERIFY2(std::abs(D.yy - .15 * shear * h) < 1e-6, qPrintable(QString::number(D.yy)));
        QVERIFY(std::abs(D.xy) < 1e-9);
        QVERIFY(std::abs(field.maxDispersion(tri) - 5.93 * shear * h) < 1e-6);

        // Fischer (1979): D_L = 0.011 U^2 W^2 / (h u*) for the given width, D_T = a_T u* h.
        DispersionModel fischer;
        fischer.source = DispersionSource::Fischer;
        fischer.fischerWidth = 12;
        field.set(g.mesh, frame, frame, 0, .001, fischer);
        D = field.dispersion(tri, w);
        const double fischerL = .011 * speed * speed * 144 / (h * shear);
        QVERIFY2(std::abs(D.xx - fischerL) < 1e-6, qPrintable(QString::number(D.xx)));
        QVERIFY2(std::abs(D.yy - .6 * shear * h) < 1e-6, qPrintable(QString::number(D.yy)));
        QVERIFY(std::abs(D.xy) < 1e-9);
        QVERIFY(std::abs(field.maxDispersion(tri) - std::max(fischerL, .6 * shear * h)) < 1e-6);
        // Without Manning's n there is no shear velocity and so no dispersion, not a division.
        g.mesh.manningN.clear();
        field.set(g.mesh, frame, frame, 0, .001, fischer);
        QCOMPARE(field.maxDispersion(tri), 0.);
        g.mesh.manningN.assign(g.cells.size(), float(manning));

        frame.eddyViscosity.assign(g.cells.size(), .4f);
        DispersionModel eddy;
        eddy.source = DispersionSource::EddyViscosity;
        eddy.schmidt = 2;
        field.set(g.mesh, frame, frame, 0, .001, eddy);
        D = field.dispersion(tri, w);
        QVERIFY(std::abs(D.xx - .2) < 1e-7 && std::abs(D.yy - .2) < 1e-7 && std::abs(D.xy) < 1e-9);

        // A file without the dataset gives no dispersion rather than garbage.
        frame.eddyViscosity.clear();
        field.set(g.mesh, frame, frame, 0, .001, eddy);
        QCOMPARE(field.maxDispersion(tri), 0.);
    }

    // ---- Phase 3: release, fate, tallies ---------------------------------------

    /** Closed basin, pulse with decay and a maximum life: released mass equals the sum of
     * every other balance term at every output, decayed mass follows M(1 - e^{-kt}), and
     * after the maximum life everything has expired. */
    void balanceClosesWithDecayAndExpiry()
    {
        const auto g = makeGrid(16, 16, 16, 16, false);
        const QPointF center(8, 8);
        const auto frame = analyticFrame(
            g, 0, 1,
            [center](QPointF p) { return QPointF(-(p.y() - center.y()), p.x() - center.x()) * .1; },
            false);
        TracerSettings settings;
        settings.decayRate = .01;
        settings.maxLife = 150;
        settings.seed = 5;
        settings.dispersion.longitudinal = settings.dispersion.transverse = .001;
        ReleaseSchedule schedule;
        schedule.mass = 10;
        schedule.particleCount = 2000;
        ReleaseSource point;
        point.points[0] = {8.5, 4.5};
        std::vector<double> times;
        for (int k = 0; k <= 20; ++k)
            times.push_back(10. * k);
        TracerRun run(g.mesh, times, settings, schedule, {point});
        QFile csv(outputDir("fate") + "/balance.csv");
        QVERIFY(csv.open(QIODevice::WriteOnly | QIODevice::Text));
        QTextStream out(&csv);
        out << "time";
        for (const char *name : kBalanceTermNames)
            out << ',' << name;
        out << '\n';
        int outputs = 0;
        bool closes = true, decayAt100 = false;
        const auto sink = [&](const TracerOutputFrame &f) {
            ++outputs;
            out << f.time;
            double others = 0;
            for (int term = 0; term < BalanceTermCount; ++term) {
                out << ',' << f.balance[size_t(term)];
                if (term != Released)
                    others += f.balance[size_t(term)];
            }
            out << '\n';
            closes &=
                std::abs(f.balance[Released] - others) <= 1e-9 * std::max(1., f.balance[Released]);
            if (f.resultFrame == 10)
                decayAt100 =
                    std::abs(f.balance[DecayedMass] - 10 * (1 - std::exp(-.01 * 100))) < 1e-9;
        };
        std::atomic_bool cancel{false};
        const auto result = run.run(
            [&](int, TracerFrame &f) {
                f = frame;
                return true;
            },
            sink, cancel);
        QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
        QCOMPARE(outputs, 21);
        QVERIFY(closes);
        QVERIFY(decayAt100);
        QCOMPARE(result.unplaced, 0);
        QCOMPARE(result.heldWarnings, 0);
        QVERIFY(std::abs(result.balance[Released] - 10) < 1e-12);
        QVERIFY(std::abs(result.balance[ExpiredMass] - 10 * std::exp(-.01 * 150)) < 1e-9);
        QVERIFY(std::abs(result.balance[DecayedMass] - 10 * (1 - std::exp(-.01 * 150))) < 1e-9);
        QCOMPARE(result.balance[ActiveMass], 0.);
        QCOMPARE(result.balance[ExitedBoundaryMass], 0.);
    }

    /** Constant release: mass released grows with the rate, and completes exactly. */
    void constantReleaseFollowsTheRate()
    {
        const auto g = makeGrid(6, 6, 6, 6, false);
        const auto frame = analyticFrame(g, 0, 1, [](QPointF) { return QPointF(); }, false);
        ReleaseSchedule schedule;
        schedule.mode = ReleaseMode::Constant;
        schedule.start = 20;
        schedule.duration = 100;
        schedule.rate = .5;
        schedule.particleCount = 1000;
        ReleaseSource point;
        point.points[0] = {3.3, 3.3};
        std::vector<double> times;
        for (int k = 0; k <= 20; ++k)
            times.push_back(10. * k);
        TracerRun run(g.mesh, times, {}, schedule, {point});
        double releasedAt70 = -1, releasedAt10 = -1;
        int activeAt70 = 0;
        const auto sink = [&](const TracerOutputFrame &f) {
            if (f.resultFrame == 1)
                releasedAt10 = f.balance[Released];
            if (f.resultFrame == 7) {
                releasedAt70 = f.balance[Released];
                for (const auto &p : *f.particles)
                    activeAt70 += p.state == ParticleState::Active;
            }
        };
        std::atomic_bool cancel{false};
        const auto result = run.run(
            [&](int, TracerFrame &f) {
                f = frame;
                return true;
            },
            sink, cancel);
        QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
        QCOMPARE(releasedAt10, 0.);
        // Release times 20 + 100 (k + 1/2) / 1000 < 70 for k <= 499: half the budget, 25 units.
        QCOMPARE(activeAt70, 500);
        QVERIFY(std::abs(releasedAt70 - 25) < 1e-12);
        QVERIFY(std::abs(result.balance[Released] - 50) < 1e-12);
        QVERIFY(std::abs(result.balance[ActiveMass] - 50) < 1e-12);
    }

    /** A cell that dries strands its particle in place; rewetting frees it. */
    void dryCellStrandsAndRewets()
    {
        const auto g = makeGrid(3, 1, 3, 1, false);
        const auto wet = analyticFrame(g, 0, 1, [](QPointF) { return QPointF(); }, false);
        auto dry = wet;
        dry.depth[1] = 0;
        ReleaseSchedule schedule;
        schedule.particleCount = 1;
        ReleaseSource point;
        point.points[0] = {1.5, .5};
        TracerSettings settings;
        settings.decayWhileStranded = false;
        settings.decayRate = .01;
        const std::vector<double> times{0, 10, 20, 30, 40, 50};
        // Frames: wet, wet, dry, dry, wet, wet. A step's field is blended at its midpoint.
        const std::vector<const TracerFrame *> frames{&wet, &wet, &dry, &dry, &wet, &wet};
        TracerRun run(g.mesh, times, settings, schedule, {point});
        std::vector<ParticleState> states;
        std::vector<double> masses;
        const auto sink = [&](const TracerOutputFrame &f) {
            states.push_back(f.particles->front().state);
            masses.push_back(f.particles->front().mass);
            if (f.resultFrame > 0) // the first output precedes the release
                QCOMPARE(f.particles->front().position, point.points[0]);
        };
        std::atomic_bool cancel{false};
        const auto result = run.run(
            [&](int i, TracerFrame &f) {
                f = *frames[size_t(i)];
                return true;
            },
            sink, cancel);
        QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
        const std::vector<ParticleState> expected{ParticleState::Pending, ParticleState::Active,
                                                  ParticleState::Active,  ParticleState::Stranded,
                                                  ParticleState::Active,  ParticleState::Active};
        QCOMPARE(states.size(), expected.size());
        for (size_t i = 0; i < expected.size(); ++i)
            QCOMPARE(int(states[i]), int(expected[i]));
        // No decay while stranded: the mass is unchanged across the dry step.
        QCOMPARE(masses[3], masses[2]);
        QVERIFY(masses[4] < masses[3]);
        QVERIFY(std::abs(run.particles().front().age - 50) < 1e-12);
    }

    /** Open channel: every particle leaves through the downstream boundary, and the
     * per-edge exit tallies add up to the released mass. */
    void flushedChannelExitsEverything()
    {
        const auto g = makeGrid(20, 4, 20, 4, false);
        const auto frame = analyticFrame(g, 0, 1, [](QPointF) { return QPointF(1, 0); }, true);
        ReleaseSchedule schedule;
        schedule.mass = 7;
        schedule.particleCount = 500;
        ReleaseSource line;
        line.kind = ReleaseSource::Kind::Segment;
        line.points[0] = {2, .5};
        line.points[1] = {2, 3.5};
        TracerSettings settings;
        settings.dispersion.longitudinal = .01;
        settings.dispersion.transverse = .005;
        std::vector<double> times;
        for (int k = 0; k <= 12; ++k)
            times.push_back(5. * k);
        TracerRun run(g.mesh, times, settings, schedule, {line});
        std::atomic_bool cancel{false};
        const auto result = run.run(
            [&](int, TracerFrame &f) {
                f = frame;
                return true;
            },
            {}, cancel);
        QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
        QVERIFY(std::abs(result.balance[ExitedBoundaryMass] - 7) < 1e-9);
        QCOMPARE(result.balance[ActiveMass], 0.);
        double tallied = 0;
        for (const auto &[edge, mass] : result.boundaryExits) {
            tallied += mass;
            QCOMPARE(g.mesh.display->neighbors[size_t(edge.first)][size_t(edge.second)], -1);
            const auto &ids = g.mesh.display->triangles[size_t(edge.first)];
            QVERIFY(std::abs(g.vx[size_t(ids[(edge.second + 1) % 3])] - 20) < 1e-12);
        }
        QVERIFY(std::abs(tallied - 7) < 1e-9);
    }

    /** A cell draining into the 1D network removes particles at rate |s| / h. */
    void couplingRemovesAtTheExpectedRate()
    {
        const auto g = makeGrid(3, 3, 3, 3, false);
        auto frame = analyticFrame(g, 0, 1, [](QPointF) { return QPointF(); }, false);
        frame.couplingFlux.assign(g.cells.size(), 0.f);
        frame.couplingFlux[4] = -.005f;
        ReleaseSchedule schedule;
        schedule.mass = 1;
        schedule.particleCount = 20000;
        std::vector<ReleaseSource> sources(2);
        for (auto &s : sources)
            s.kind = ReleaseSource::Kind::Triangle;
        sources[0].points = {QPointF(1, 1), QPointF(2, 1), QPointF(2, 2)};
        sources[1].points = {QPointF(1, 1), QPointF(2, 2), QPointF(1, 2)};
        std::vector<double> times;
        for (int k = 0; k <= 20; ++k)
            times.push_back(10. * k);
        TracerRun run(g.mesh, times, {}, schedule, sources);
        std::atomic_bool cancel{false};
        const auto result = run.run(
            [&](int, TracerFrame &f) {
                f = frame;
                return true;
            },
            {}, cancel);
        QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
        const double remaining = result.balance[ActiveMass], expected = std::exp(-.005 * 200 / 1.);
        writeJson(outputDir("fate") + "/coupling_removal.json",
                  QJsonObject{{"remaining_fraction", remaining}, {"expected", expected}});
        // Standard error of the fraction: sqrt(p(1-p)/n) = 0.0034.
        QVERIFY2(std::abs(remaining - expected) < .012, qPrintable(QString::number(remaining)));
        QVERIFY(std::abs(result.balance[Exited1DMass] + remaining - 1) < 1e-9);
        QCOMPARE(int(result.couplingExits.size()), 1);
        QCOMPARE(result.couplingExits.begin()->first, 4);
    }

    /** Concentration is mass per water volume of the cell. */
    void concentrationBinsMassOverWaterVolume()
    {
        const auto g = makeGrid(4, 4, 4, 4, false);
        const auto frame = analyticFrame(g, 0, 2, [](QPointF) { return QPointF(); }, false);
        ReleaseSchedule schedule;
        schedule.mass = 8;
        schedule.particleCount = 100;
        ReleaseSource point;
        point.points[0] = {1.5, 1.5}; // cell 5
        TracerRun run(g.mesh, {0, 10}, {}, schedule, {point});
        std::vector<float> concentration;
        const auto sink = [&](const TracerOutputFrame &f) {
            if (f.resultFrame == 1)
                concentration = f.concentration;
        };
        std::atomic_bool cancel{false};
        const auto result = run.run(
            [&](int, TracerFrame &f) {
                f = frame;
                return true;
            },
            sink, cancel);
        QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
        QCOMPARE(int(concentration.size()), 16);
        double total = 0;
        for (size_t c = 0; c < concentration.size(); ++c) {
            total += double(concentration[c]) * 1 * 2;
            if (c != 5)
                QCOMPARE(concentration[c], 0.f);
        }
        QVERIFY(std::abs(double(concentration[5]) - 8. / (1 * 2)) < 1e-6);
        QVERIFY(std::abs(total - 8) < 1e-6);
    }

    /** First arrival at a target cell set happens within one step of the travel time. */
    void arrivalTimesMatchTravelTime()
    {
        const auto g = makeGrid(20, 4, 20, 4, false);
        const auto frame = analyticFrame(g, 0, 1, [](QPointF) { return QPointF(.5, 0); }, true);
        ReleaseSchedule schedule;
        schedule.particleCount = 50;
        ReleaseSource point;
        point.points[0] = {2.5, 2};
        TracerSettings settings;
        settings.maxStep = 1;
        ArrivalTarget target;
        target.name = "column 15";
        for (int j = 0; j < 4; ++j)
            target.cells.push_back(j * 20 + 15);
        TracerRun run(g.mesh, {0, 50}, settings, schedule, {point}, {target});
        std::atomic_bool cancel{false};
        const auto result = run.run(
            [&](int, TracerFrame &f) {
                f = frame;
                return true;
            },
            {}, cancel);
        QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
        QCOMPARE(int(result.firstArrival.size()), 1);
        for (float t : result.firstArrival[0]) {
            QVERIFY(std::isfinite(t));
            // x = 2.5 + 0.5 t reaches 15 at t = 25; recorded at the end of that or the next step.
            QVERIFY2(t >= 25 - 1e-9 && t <= 26 + 1e-9, qPrintable(QString::number(t)));
        }
    }
};

QTEST_GUILESS_MAIN(ParticleTraceSolverTest)
#include "test_particletracesolver.moc"
