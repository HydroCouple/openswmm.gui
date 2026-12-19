#ifndef ICONFACTORY_H
#define ICONFACTORY_H

/**
 * @file      iconfactory.h
 * @brief     UI redesign P3 — theme-aware icon rendering.
 *
 * UI redesign P3 — theme-aware icon rendering. The repo's ~120 chrome
 * SVGs hardcode a mid-gray glyph family (#777777 and friends), which is
 * unreadable on a dark theme. IconFactory::icon(alias) returns a QIcon
 * backed by ThemedIconEngine, which substitutes that gray family with
 * the current theme's text color, and the accent sentinel #0071BF with
 * the theme's accent, AT RENDER TIME (per QIcon mode and state: normal =
 * text + accent, selected = selection text, disabled = both mixed 42 %
 * toward the window, checked = accentInk; on the status bar, Surface::Bar,
 * one tone, the white of the bar's values) — the SVG files on disk keep
 * the gray and the sentinel. Chrome code asks IconFactory for every
 * `:/swmmvis/` glyph (interface modernization V5 moved the last plain
 * QIcon(path) sites); a plain QIcon(path) would draw the light-scheme
 * gray on every scheme.
 *
 * Pixmaps are cached per (alias, surface, scheme, contrast, mode, state,
 * size, scale); a theme or contrast flip changes the cache key, so repaints
 * pick up recolored glyphs with no explicit invalidation.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include <QColor>
#include <QIcon>
#include <QString>

namespace openswmmvis::ui
{

class IconFactory
{
public:
    /*! The surface an icon is drawn on, which sets its tones. */
    enum class Surface {
        Window, ///< window, panel and ribbon surfaces: glyph + accent, by mode and state
        Bar     ///< the status bar's ink bar: one tone, the white of the bar's values
    };

    /*! Themed icon for a `:/swmmvis/` qrc alias (pass just the alias,
     *  for example "Open"). Returns a null QIcon when the alias does not
     *  resolve.
     * @param[in] alias Resource name without :/swmmvis/ prefix. Exact spelling identifies a process-cached QIcon.
     * @param[in] surface Surface the icon is drawn on (plan section 4.5: on the status bar a
     *   glyph is one tone).
     * @return Value icon whose engine resolves colors at rendering, or null when no resource exists. Resource existence alone does not establish valid SVG content.
     * @note QIcon owns the custom engine. Uses unsynchronized static/QPixmapCache state and must run on the GUI thread; no resource bytes are modified.
     */
    static QIcon icon(const QString &alias, Surface surface = Surface::Window);

    /*! @return @p icon drawn at @p size (logical pixels, @p dpr scale) in one flat @p color, for
     *  glyphs on an accent fill or a tinted toggle. A null icon gives a transparent pixmap. */
    static QPixmap tinted(const QIcon &icon, const QSize &size, qreal dpr, const QColor &color);
};

} // namespace openswmmvis::ui

#endif // ICONFACTORY_H
