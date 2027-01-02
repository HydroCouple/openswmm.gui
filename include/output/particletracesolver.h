// GPL-3.0-or-later

/**
 * @file      particletracesolver.h
 * @brief     Dispersion model and step limits of the particle tracer, as the
 *            dialogs edit them and the project file stores them.
 *
 * The tracer's numerics (mesh, field reconstruction, random walk) live in the
 * engine's particle tracking post-processor (openswmm_particle_tracking.h);
 * particletracejob.cpp hands these settings to it.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#pragma once

namespace openswmmvis::particles
{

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

/** @brief Step limits of the random walk. */
struct TracerStepLimits {
    double courant = .25;        ///< sub-step <= courant * altitude / |u + drift|
    double diffusionNumber = .1; ///< sub-step <= diffusionNumber * altitude^2 / (2 D_max)
    int maxSubsteps = 100000;    ///< hitting it holds the particle for the step
};

} // namespace openswmmvis::particles
