/**
 * @file      overlaychrome.h
 * @brief     Colors, fonts and shadows shared by the 3D view's map overlays.
 * @details   3D globe viewer design spec section 1: every overlay is a QWidget above the map with the
 *            refresh spec's tokens and its shadow, 0 6px 16px at 16 % ink in light and 45 % black in
 *            dark. Font sizes are given as in the images, where 12.5 is the platform UI font.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_UI_WIDGETS_OVERLAYCHROME_H
#define OPENSWMMVIS_UI_WIDGETS_OVERLAYCHROME_H

#include <QColor>
#include <QFont>
#include <QRectF>

class QPainter;

namespace openswmmvis::ui
{

/*!
 * \struct OverlayColors
 * \brief The theme tokens the overlays paint with, read from the current theme.
 */
struct OverlayColors {
    QColor raised, sunken, text, hint, border, controlBorder, accent, accentText, accentSoft,
        accentInk, flag, focus, shadow;
    bool dark = false;

    /*! \brief The current theme's colors. */
    static OverlayColors current();
};

/*! \brief How far a card's shadow reaches past its edge: room to leave around it. */
constexpr int kOverlayShadowMargin = 22;

/*!
 * \brief Paints the overlay shadow (0 6px 16px) under a rounded rectangle.
 * \param rect   The card's rectangle.
 * \param radius Its corner radius.
 * \param offsetY Vertical offset (6 for cards, 1 for the segment pill).
 * \param blur   Blur radius (16 for cards, 2 for the segment pill).
 */
void paintOverlayShadow(QPainter &painter, const QRectF &rect, double radius, const QColor &color,
                        double offsetY = 6.0, double blur = 16.0);

/*!
 * \struct OverlayGlyph
 * \brief A glyph in the refresh's icon style: SVG path data on a 24 grid, 1.5 px round strokes, a
 *        body in the glyph tone and an optional accent part.
 */
struct OverlayGlyph {
    const char *tone;   ///< Path data drawn in the glyph tone.
    const char *accent; ///< Path data drawn in the accent, or nullptr.
};

inline constexpr OverlayGlyph kGlyphLock{
    "M6.5 11h11a1.5 1.5 0 0 1 1.5 1.5v6a1.5 1.5 0 0 1-1.5 1.5h-11A1.5 1.5 0 0 1 5 18.5v-6A1.5 1.5 "
    "0 0 1 6.5 11z",
    "M8.5 11V8a3.5 3.5 0 0 1 7 0v3"};
inline constexpr OverlayGlyph kGlyphTerrain{"M3 19.5 9.5 8l4 6.5 2.5-3.5 5 8.5z", "M7.2 12h4.6"};
inline constexpr OverlayGlyph kGlyphChevronRight{"M9 6l6 6-6 6", nullptr};
inline constexpr OverlayGlyph kGlyphChevronLeft{"M15 6l-6 6 6 6", nullptr};

/*! \brief Paints \p glyph into \p box (its 24 grid scaled to the box). */
void paintGlyph(QPainter &painter, const QRectF &box, const OverlayGlyph &glyph, const QColor &tone,
                const QColor &accent);

/*! \brief The platform UI font at a size given as in the images (12.5 = the platform size). */
QFont overlayFont(double imageSize, QFont::Weight weight = QFont::Normal);
/*! \brief The platform fixed font at a size given as in the images. */
QFont overlayFixedFont(double imageSize, QFont::Weight weight = QFont::Normal);

} // namespace openswmmvis::ui

#endif // OPENSWMMVIS_UI_WIDGETS_OVERLAYCHROME_H
