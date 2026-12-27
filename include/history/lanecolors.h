/**
 * @file      lanecolors.h
 * @brief     The color of each scenario's lane in the revision graph and on its card.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Lane 0 is Baseline's slate; the other lanes cycle through eight hues. Each color keeps 3:1
 * against the raised surface of its scheme (tests/gui/test_theme_contrast.cpp).
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef LANECOLORS_H
#define LANECOLORS_H

#include <QColor>

namespace openswmmvis::history
{

/// The color of @p lane on a light (@p dark false) or dark surface.
inline QColor laneColor(int lane, bool dark)
{
    static const QRgb light[] = {0x5f6b7a, 0x1a5fd0, 0xb45309, 0x7c3aed, 0x0f766e,
                                 0xbe185d, 0x4d7c0f, 0xa16207, 0x2563eb};
    static const QRgb onDark[] = {0x9aa5b1, 0x6aa8ff, 0xf59e4b, 0xa78bfa, 0x2dd4bf,
                                  0xf472b6, 0xa3e635, 0xfacc15, 0x60a5fa};
    constexpr int hues = 8;
    const int i = lane <= 0 ? 0 : 1 + (lane - 1) % hues;
    return QColor(dark ? onDark[i] : light[i]);
}

} // namespace openswmmvis::history

#endif // LANECOLORS_H
