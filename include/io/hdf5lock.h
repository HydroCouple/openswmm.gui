/**
 * @file      hdf5lock.h
 * @brief     The process-wide lock every HDF5 call in the GUI must hold.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * The bundled HDF5 is not thread-safe. Mesh2DH5Reader serializes its calls
 * with this recursive mutex; any other HDF5 user in the process (the particle
 * tracer's sidecar writer and reader) must take the same lock, or two threads
 * will corrupt the library's global state.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_IO_HDF5LOCK_H
#define OPENSWMMVIS_IO_HDF5LOCK_H

#include <mutex>

namespace openswmmvis::io
{

/** @return The process-wide recursive mutex guarding every HDF5 call. */
std::recursive_mutex &hdf5Mutex();

using Hdf5Lock = std::lock_guard<std::recursive_mutex>;

} // namespace openswmmvis::io

#endif // OPENSWMMVIS_IO_HDF5LOCK_H
