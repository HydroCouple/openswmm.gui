/**
 * @file extensionresultsreader.h
 * @brief Native results cursors behind the optional SDK IResultsReader capability.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once
#include "sdk/IResultsReader.hpp"
#include <QString>
#include <memory>

namespace openswmmvis
{
/** @brief Open an independent cursor on a saved 1D (`.out`) or 2D (`.h5`) results file.
 * @param[in] path Results file; the suffix `.out` selects the 1D reader, any other the 2D reader.
 * @param[out] error Optional reason on failure.
 * @return Owned cursor, or null. Any thread: the cursor touches no window or map layer, and 2D
 *   reads take the application's HDF5 lock. */
std::unique_ptr<OpenSWMM::Sdk::IResultsCursor> openResultsCursor(const QString &path,
                                                                 QString *error = nullptr);
}
