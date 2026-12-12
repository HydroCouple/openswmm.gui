// GPL-3.0-or-later

/**
 * @file      particletracesolver.h
 * @brief     Headless particle tracking on saved 2D results: mesh, hydraulic
 *            field, cell walk, advection and random-walk dispersion.
 *
 * The solver works in the results file's own frame: SI meters, file cell
 * indices, and the display sub-triangle fan the reader exposes (one triangle
 * per triangle cell, two per quad). Discharge inside a triangle is the RT0
 * reconstruction of the cell's outward edge fluxes, so every edge's normal
 * flux is reproduced exactly and a zero-flux wall cannot be crossed by
 * advection. Depth and the depth-weighted dispersion tensor G = h D are
 * interpolated linearly from vertex values, so velocity q/h is continuous
 * inside a cell and the Ito drift (1/h) div G is an ordinary gradient.
 *
 * Nothing here touches Qt widgets, HDF5 or the map; tests feed analytic
 * frames straight into TracerField.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#pragma once
#include "render/flowparticlemesh.h"
#include <QPointF>
#include <QString>
#include <array>
#include <memory>
#include <vector>

namespace openswmmvis::particles
{

/** @brief Static mesh for tracking: display triangles, their cells and edge flux slots. */
struct TracerMesh {
    static constexpr int kEdgeStride = 4; ///< flux layout [cell * 4 + localEdge]

    std::shared_ptr<OpenSWMM::Render::FlowParticleMesh>
        display;                   ///< vertices (m), triangles, neighbors, grid
    std::vector<int> triangleCell; ///< display triangle -> file cell
    std::vector<std::array<int, 3>>
        edgeSlot; ///< per triangle edge: index into a flux array, or -1 for a quad diagonal
    std::vector<double> triangleArea;      ///< m2, positive
    std::vector<double> cellArea;          ///< m2 per file cell
    std::vector<double> minAltitude;       ///< per triangle, m: 2A / longest edge
    std::vector<int> vertexTriangleOffset; ///< CSR vertex -> incident triangles
    std::vector<int> vertexTriangleIndex;
    std::vector<float> manningN; ///< optional per cell (Mesh2_face_mannings_n), for Elder
    int cellCount = 0;

    /** @brief Build from reader outputs.
     * @param vx,vy Vertex coordinates in meters.
     * @param cells File connectivity {v0,v1,v2,v3}, v3 = -1 for a triangle; edge e joins v[(e+1)%nv], v[(e+2)%nv].
     * @param triangles Display fan; @p faceMap gives each triangle's cell.
     * @return False with @p error set on inconsistent input (bad index, degenerate triangle, display edge that is neither a cell edge nor a diagonal). */
    static bool build(const std::vector<double> &vx, const std::vector<double> &vy,
                      const std::vector<std::array<int, 4>> &cells,
                      const std::vector<std::array<int, 3>> &triangles,
                      const std::vector<int> &faceMap, TracerMesh &out, QString *error = nullptr);

    int triangleCount() const { return int(triangleCell.size()); }
    /** @brief Barycentric weights of @p p in triangle @p tri (affine; negative outside). */
    std::array<double, 3> weights(int tri, QPointF p) const;
    /** @brief Gradients of the three barycentric weights (1/m). */
    std::array<QPointF, 3> weightGradients(int tri) const;
    /** @brief Display triangle containing @p p, or -1. Grid candidates then exact test. */
    int locate(QPointF p) const;
};

/** @brief One saved hydraulic frame in file layout. */
struct TracerFrame {
    double time = 0;                  ///< seconds
    std::vector<float> depth;         ///< [cellCount], m
    std::vector<float> edgeFlux;      ///< [cellCount * kEdgeStride], outward m3/s
    std::vector<float> eddyViscosity; ///< optional [cellCount], m2/s (Mesh2_face_eddy_viscosity)
    std::vector<float>
        couplingFlux; ///< optional [cellCount], m/s, positive into 2D (Mesh2_face_coupling_flux)
};

enum class DispersionSource : unsigned char {
    Constant,      ///< user longitudinal and transverse coefficients
    Elder,         ///< D_L = a_L u* h, D_T = a_T u* h, u* = sqrt(g) n |u| / h^(1/6)
    EddyViscosity, ///< isotropic nu_t / Sc from the saved eddy viscosity
    Fischer,       ///< D_L = 0.011 |u|^2 W^2 / (h u*), D_T = a_T u* h, u* as Elder (Fischer 1979)
};

struct DispersionModel {
    DispersionSource source = DispersionSource::Constant;
    double longitudinal = 0, transverse = 0;                ///< m2/s, Constant
    double elderLongitudinal = 5.93, elderTransverse = .15; ///< Elder factors
    double schmidt = 1;                                     ///< EddyViscosity divisor
    double fischerWidth = 10, fischerTransverse = .6;       ///< Fischer: channel width W (m), a_T
};

/** @brief Symmetric 2x2 tensor. */
struct TracerTensor {
    double xx = 0, xy = 0, yy = 0;
    double largestEigenvalue() const;
};

/** @brief Hydraulics at one instant, blended linearly between two frames. */
class TracerField
{
public:
    /** @brief Blend @p a and @p b at time @p t (clamped to [a.time, b.time]; equal times use @p a).
     * A cell is wet when its blended depth exceeds @p dryDepth. Vertex depth and vertex
     * G = h D are area-weighted means over wet incident triangles; dry vertices carry 0.
     * The dispersion tensor of a cell is D_T I + (D_L - D_T) u u^T / |u|^2 with the
     * cell-mean velocity u; it is isotropic D_T below 1e-6 m/s. */
    void set(const TracerMesh &mesh, const TracerFrame &a, const TracerFrame &b, double t,
             double dryDepth, const DispersionModel &dispersion = {});
    bool wet(int tri) const { return wet_[size_t(tri)] != 0; }
    double cellDepth(int tri) const { return cellDepth_[size_t(tri)]; }
    /** @brief Outward flux through edge e of display triangle @p tri, m3/s (diagonals closed per sub-triangle). */
    double edgeFlux(int tri, int e) const { return flux_[size_t(tri)][size_t(e)]; }
    /** @brief RT0 unit-width discharge q (m2/s) at barycentric @p w. Zero in a dry triangle. */
    QPointF discharge(int tri, const std::array<double, 3> &w) const;
    /** @brief Depth at barycentric @p w, never below the dry depth. */
    double depth(int tri, const std::array<double, 3> &w) const;
    /** @brief Velocity q/h (m/s). */
    QPointF velocity(int tri, const std::array<double, 3> &w) const;
    /** @brief Dispersion tensor D(x) = G(x)/h(x), m2/s. */
    TracerTensor dispersion(int tri, const std::array<double, 3> &w) const;
    /** @brief Ito drift (1/h) div G, m/s; G is linear on the triangle. */
    QPointF drift(int tri, const std::array<double, 3> &w) const;
    /** @brief Bound on the largest dispersion eigenvalue anywhere in the triangle. */
    double maxDispersion(int tri) const { return maxDispersion_[size_t(tri)]; }
    /** @brief Blended 1D coupling flux of the triangle's cell, m/s, positive into 2D; 0 when absent. */
    double couplingFlux(int tri) const { return coupling_[size_t(tri)]; }
    double dryDepth() const { return dryDepth_; }

private:
    const TracerMesh *mesh_ = nullptr;
    double dryDepth_ = 0;
    std::vector<std::array<double, 3>> flux_; ///< per display triangle, outward
    std::vector<double> cellDepth_;           ///< per display triangle (its cell's depth)
    std::vector<double> coupling_;            ///< per display triangle
    std::vector<double> vertexDepth_;
    std::vector<TracerTensor> vertexG_;
    std::vector<double> maxDispersion_;
    std::vector<unsigned char> wet_;
};

/** @brief Counter-based random stream: a pure function of (seed, particle, counter), so a
 * run does not depend on thread count or particle order. Same mixing as the engine's
 * RwptDispersion. */
struct TracerRng {
    quint64 seed = 0, particle = 0, counter = 0;
    /** @brief Uniform in (0,1); advances the counter by one. */
    double uniform();
    /** @brief Standard normal (Box-Muller on two uniforms); advances the counter by two. */
    double normal();
};

enum class TracerFate : unsigned char {
    Moving,         ///< still inside the domain
    Held,           ///< stopped: no velocity, reflection cap or iteration cap hit
    ExitedBoundary, ///< left through an outflow boundary edge
};

struct TracerWalk {
    int triangle = -1;
    QPointF position;
    TracerFate fate = TracerFate::Moving;
    int exitTriangle = -1, exitEdge = -1; ///< set for ExitedBoundary
    int crossings = 0, reflections = 0;
};

/** @brief Move a point by displacement @p d, walking across edges.
 *
 * Entering a wet neighbor continues with the remaining displacement. A dry
 * neighbor or a boundary edge without outflow reflects the remainder
 * specularly (at most eight reflections, then Held at the edge). A boundary
 * edge with outward flux ends the walk as ExitedBoundary at the crossing.
 * @param visited When given, every triangle entered is appended, so a caller can
 * see cells the particle crossed inside one step (arrival targets). */
TracerWalk walkDisplacement(const TracerMesh &mesh, const TracerField &field, int tri, QPointF x,
                            QPointF d, std::vector<int> *visited = nullptr);

/** @brief Step limits for transport(). */
struct TracerStepLimits {
    double courant = .25;        ///< sub-step <= courant * altitude / |u + drift|
    double diffusionNumber = .1; ///< sub-step <= diffusionNumber * altitude^2 / (2 D_max)
    int maxSubsteps = 100000;    ///< hitting it returns Held
};

/** @brief Move one particle over @p dt seconds: Ito-Euler random walk with midpoint advection.
 * X' = X + (u(X_mid) + drift(X)) dt + B xi, B B^T = 2 D(X) dt, xi two standard normals drawn
 * from @p rng only when the local dispersion is positive. */
TracerWalk transport(const TracerMesh &mesh, const TracerField &field, int tri, QPointF x,
                     double dt, TracerRng &rng, const TracerStepLimits &limits = {},
                     std::vector<int> *visited = nullptr);

/** @brief Pure advection: transport() on a field whose dispersion model is empty. */
TracerWalk advect(const TracerMesh &mesh, const TracerField &field, int tri, QPointF x, double dt,
                  double courant = .25, int maxSubsteps = 100000);

} // namespace openswmmvis::particles
