/**
 * @file      losslesswebp.h
 * @brief     Reads a lossless WebP image, the format of the online terrain's tiles.
 * @details   Qt reads WebP only with its image formats add-on, which the app does not ship (owner
 *            2026-12-19: no added dependency). The online terrain needs one part of the format: a
 *            lossless still image (VP8L, RFC 9649 section 3) in the simple file container.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_LOSSLESSWEBP_H
#define OPENSWMMVIS_SCENE_LOSSLESSWEBP_H

#include <QByteArray>
#include <QImage>

namespace openswmmvis::scene
{

/*!
 * \brief The image in \p file, Format_ARGB32 when it uses transparency and Format_RGB32 otherwise.
 *        Null when the file is damaged, larger than a tile can be (1024 pixels a side), or anything
 *        other than a lossless WebP still image. Safe from any thread.
 */
[[nodiscard]] QImage decodeLosslessWebp(const QByteArray &file);

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_LOSSLESSWEBP_H
