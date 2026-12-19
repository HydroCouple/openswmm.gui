/* SPDX-License-Identifier: GPL-3.0-or-later */
/**
 * @file      gpudevicepolicy.h
 * @brief     Hand this computer's GPU device choice to the engine.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */
#pragma once

#include <QObject>
#include <QString>

#include <openswmm/engine/openswmm_engine.h>

#include "core/preferencesmanager.h"

namespace openswmmvis::simulation
{

/**
 * @brief Keep the engine's GPU device (swmm_gpu_set_device) in step with the
 * Simulation/GpuDevice preference: set it now and again whenever it changes.
 *
 * The device is a process setting of the engine, not a model option, and a GPU backend
 * keeps the device it started on until the application restarts; the engine warns when
 * a run asks for another. OPENSWMM_GPU_DEVICE, when set, overrides this inside the engine.
 * Call once, after the application object exists.
 */
inline void followGpuDevicePreference()
{
    auto *prefs = PreferencesManager::instance();
    swmm_gpu_set_device(prefs->gpuDevice());
    QObject::connect(prefs, &PreferencesManager::preferenceChanged, prefs,
                     [prefs](const QString &group, const QString &key) {
                         if (group == QLatin1String("Simulation") &&
                             key == QLatin1String("GpuDevice"))
                             swmm_gpu_set_device(prefs->gpuDevice());
                     });
}

} // namespace openswmmvis::simulation
