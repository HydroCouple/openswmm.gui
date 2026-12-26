#ifndef THEMETOKENS_H
#define THEMETOKENS_H

/**
 * @file      themetokens.h
 * @brief     UI redesign P2 — the design-token layer: one semantic color vocabulary generating
 *            both the light and dark chrome themes.
 *
 * UI redesign P2 — the design-token layer: one semantic color vocabulary
 * generating both the light and dark chrome themes. Chrome code consumes
 * roles (error, hint, banner, plot axis, ...) instead of hex literals so
 * the two schemes stay in lockstep and contrast is enforceable by test.
 *
 * Every text-role/surface pairing here meets WCAG AA (≥ 4.5:1 for text,
 * ≥ 3:1 for non-text UI glyphs) — tests/gui/test_theme_contrast.cpp
 * fails any edit that regresses that.
 *
 * Data symbology (color ramps, categorical palettes, series cycles) is
 * NOT part of this vocabulary — those encode data, not chrome, and stay
 * untouched by theming.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include <QColor>

namespace openswmmvis::ui
{

struct ThemeColors {
    // Surfaces (back to front) and primary content.
    QColor surfaceWindow; ///< window / toolbar background
    QColor surfaceRaised; ///< views, editors, cards (QPalette::Base)
    QColor surfaceSunken; ///< wells, alternate rows
    QColor text;          ///< primary text on any surface tier
    QColor hintText;      ///< secondary/placeholder text (AA on surfaces)
    QColor border;        ///< separators, frames

    // Interaction.
    QColor accent;        ///< brand/interactive color (links, checked)
    QColor accentText;    ///< text painted on accent fills
    QColor focusRing;     ///< keyboard-focus outline (≥ 3:1 on surfaces)
    QColor selectionFill; ///< item-view selection background
    QColor selectionText; ///< text on selectionFill

    // Semantic status (used as text colors on surfaces).
    QColor error;
    QColor warning;
    QColor success;
    QColor info;

    // Inline banners (message strips inside dialogs).
    QColor bannerErrorBg, bannerErrorFg;
    QColor bannerSuccessBg, bannerSuccessFg;
    QColor bannerInfoBg, bannerInfoFg;

    // Plot chrome (profile/mesh plot widgets — axes, not data series).
    QColor plotBackground;
    QColor plotAxis;
    QColor plotGrid;
    QColor plotConduit;
    QColor plotNodeBar;
    QColor plotNodeLabel;

    // Map canvas chrome.
    QColor canvasSelectionHighlight;

    // Control chrome (interface modernization V1).
    QColor controlBorder; ///< outlines of inputs, combo boxes, check boxes (>= 3:1 on surfaces)
    QColor accentSoft;    ///< hover and checked fill behind text and glyphs
    QColor accentInk;     ///< accent-colored text and glyphs on accentSoft or sunken surfaces
    QColor barSurface;    ///< status bar background
    QColor barText;       ///< text on barSurface
    QColor flag;          ///< contextual-tab marker; never the only cue and never text on light

    // Scenario change kinds: the history overlay, its chips and legends. A kind also differs in
    // line style and glyph, so it never rests on colour alone. The stroke draws on the map
    // (>= 3:1 on surfaceRaised); the chip text reads on the chip (>= 4.5:1).
    QColor changeAdded;            ///< added object: solid line, "+" badge
    QColor changeAddedChip;        ///< chip fill for added
    QColor changeAddedChipText;    ///< chip label for added
    QColor changeRemoved;          ///< removed object: dashed ghost, "−" badge
    QColor changeRemovedChip;      ///< chip fill for removed
    QColor changeRemovedChipText;  ///< chip label for removed
    QColor changeModified;         ///< modified object: halo outline, "~" badge
    QColor changeModifiedHalo;     ///< halo drawn at 50 % under a modified element
    QColor changeModifiedChip;     ///< chip fill for modified
    QColor changeModifiedChipText; ///< chip label for modified
    QColor changeMoved;            ///< moved object: dashed ring at the old spot and leader
    QColor changeMovedChip;        ///< chip fill for moved
    QColor changeMovedChipText;    ///< chip label for moved
    QColor changeConflict;         ///< conflict in a patch preview: ring, "!" badge
    QColor changeConflictChip;     ///< chip fill for conflict
    QColor changeConflictChipText; ///< chip label for conflict
    QColor changeInfo;             ///< informational change state ("Commit first")
    QColor changeInfoChip;         ///< chip fill for info
    QColor changeInfoChipText;     ///< chip label for info
};

/**
 * @brief Access the compiled light-theme semantic color vocabulary.
 * @return Immutable process-lifetime table reference; contains chrome colors rather than data-series color ramps.
 */
inline const ThemeColors &lightColors()
{
    static const ThemeColors c = {
        /* surfaceWindow */ QColor(0xF2, 0xF6, 0xFA),
        /* surfaceRaised */ QColor(0xFF, 0xFF, 0xFF),
        /* surfaceSunken */ QColor(0xE7, 0xEE, 0xF5),
        /* text          */ QColor(0x0A, 0x1C, 0x2E),
        /* hintText      */ QColor(0x4A, 0x64, 0x80),
        /* border        */ QColor(0xCB, 0xD8, 0xE4),

        /* accent        */ QColor(0x00, 0x71, 0xBF),
        /* accentText    */ QColor(0xFF, 0xFF, 0xFF),
        /* focusRing     */ QColor(0x0A, 0x84, 0xE0),
        /* selectionFill */ QColor(0xCF, 0xE5, 0xFA), // soft selection (D8)
        /* selectionText */ QColor(0x0A, 0x1C, 0x2E),

        /* error         */ QColor(0xB4, 0x23, 0x18),
        /* warning       */ QColor(0x8A, 0x4B, 0x00),
        /* success       */ QColor(0x1F, 0x6B, 0x42),
        /* info          */ QColor(0x00, 0x71, 0xBF),

        /* bannerErrorBg   */ QColor(0xF9, 0xDE, 0xDC),
        /* bannerErrorFg   */ QColor(0x7A, 0x17, 0x10),
        /* bannerSuccessBg */ QColor(0xDF, 0xF2, 0xE7),
        /* bannerSuccessFg */ QColor(0x14, 0x50, 0x2F),
        /* bannerInfoBg    */ QColor(0xDC, 0xEE, 0xFC),
        /* bannerInfoFg    */ QColor(0x00, 0x51, 0x8C),

        /* plotBackground */ QColor(0xFF, 0xFF, 0xFF),
        /* plotAxis       */ QColor(0x4A, 0x64, 0x80),
        /* plotGrid       */ QColor(0xDC, 0xE5, 0xEE),
        /* plotConduit    */ QColor(0x1F, 0x33, 0x47),
        /* plotNodeBar    */ QColor(0x12, 0x26, 0x3A),
        /* plotNodeLabel  */ QColor(0x0A, 0x1C, 0x2E),

        /* canvasSelectionHighlight */ QColor(0x00, 0xB8, 0xD9),

        /* controlBorder */ QColor(0x6B, 0x82, 0x98),
        /* accentSoft    */ QColor(0xDC, 0xEE, 0xFC),
        /* accentInk     */ QColor(0x00, 0x51, 0x8C),
        /* barSurface    */ QColor(0x0A, 0x1C, 0x2E),
        /* barText       */ QColor(0xC9, 0xDC, 0xEE),
        /* flag          */ QColor(0xF2, 0x9F, 0x38),

        /* changeAdded            */ QColor(0x1E, 0x8E, 0x3E),
        /* changeAddedChip        */ QColor(0xE6, 0xF4, 0xEA),
        /* changeAddedChipText    */ QColor(0x0D, 0x65, 0x2D),
        /* changeRemoved          */ QColor(0xD9, 0x30, 0x25),
        /* changeRemovedChip      */ QColor(0xFC, 0xE8, 0xE6),
        /* changeRemovedChipText  */ QColor(0xA5, 0x0E, 0x0E),
        /* changeModified         */ QColor(0xE3, 0x74, 0x00),
        /* changeModifiedHalo     */ QColor(0xF9, 0xAB, 0x00),
        /* changeModifiedChip     */ QColor(0xFE, 0xF3, 0xD6),
        /* changeModifiedChipText */ QColor(0x8A, 0x46, 0x00),
        /* changeMoved            */ QColor(0x6E, 0x77, 0x81),
        /* changeMovedChip        */ QColor(0xEC, 0xEF, 0xF3),
        /* changeMovedChipText    */ QColor(0x3D, 0x46, 0x51),
        /* changeConflict         */ QColor(0xC2, 0x41, 0x0C),
        /* changeConflictChip     */ QColor(0xFD, 0xE4, 0xD0),
        /* changeConflictChipText */ QColor(0x9A, 0x34, 0x12),
        /* changeInfo             */ QColor(0x1A, 0x5F, 0xD0),
        /* changeInfoChip         */ QColor(0xE8, 0xF0, 0xFE),
        /* changeInfoChipText     */ QColor(0x12, 0x3F, 0x8F),
    };
    return c;
}

/**
 * @brief Access the compiled dark-theme semantic color vocabulary.
 * @return Immutable process-lifetime table reference. No palette/application mutation occurs.
 */
inline const ThemeColors &darkColors()
{
    static const ThemeColors c = {
        /* surfaceWindow */ QColor(0x0F, 0x1D, 0x2B),
        /* surfaceRaised */ QColor(0x15, 0x27, 0x37),
        /* surfaceSunken */ QColor(0x0B, 0x16, 0x22),
        /* text          */ QColor(0xE4, 0xED, 0xF5),
        /* hintText      */ QColor(0x9D, 0xB2, 0xC6),
        /* border        */ QColor(0x2A, 0x45, 0x59),

        /* accent        */ QColor(0x4F, 0xB2, 0xFF),
        /* accentText    */ QColor(0x06, 0x22, 0x3A),
        /* focusRing     */ QColor(0x4F, 0xB2, 0xFF),
        /* selectionFill */ QColor(0x1F, 0x4A, 0x70), // soft selection (D8)
        /* selectionText */ QColor(0xE4, 0xED, 0xF5),

        /* error         */ QColor(0xF3, 0x90, 0x8A),
        /* warning       */ QColor(0xF0, 0xB4, 0x5A),
        /* success       */ QColor(0x7F, 0xD0, 0xA0),
        /* info          */ QColor(0x4F, 0xB2, 0xFF),

        /* bannerErrorBg   */ QColor(0x3A, 0x15, 0x13),
        /* bannerErrorFg   */ QColor(0xF5, 0xB8, 0xB3),
        /* bannerSuccessBg */ QColor(0x12, 0x30, 0x1C),
        /* bannerSuccessFg */ QColor(0xA8, 0xDD, 0xB8),
        /* bannerInfoBg    */ QColor(0x10, 0x30, 0x4C),
        /* bannerInfoFg    */ QColor(0xA9, 0xCC, 0xF5),

        /* plotBackground */ QColor(0x12, 0x21, 0x2F),
        /* plotAxis       */ QColor(0x9D, 0xB2, 0xC6),
        /* plotGrid       */ QColor(0x26, 0x39, 0x4C),
        /* plotConduit    */ QColor(0xC3, 0xD2, 0xE0),
        /* plotNodeBar    */ QColor(0xD5, 0xE0, 0xEA),
        /* plotNodeLabel  */ QColor(0xED, 0xF3, 0xF8),

        /* canvasSelectionHighlight */ QColor(0x33, 0xD6, 0xF5),

        /* controlBorder */ QColor(0x5F, 0x7A, 0x94),
        /* accentSoft    */ QColor(0x1B, 0x3F, 0x5E),
        /* accentInk     */ QColor(0x9C, 0xCD, 0xF5),
        /* barSurface    */ QColor(0x08, 0x14, 0x1F),
        /* barText       */ QColor(0x9D, 0xB4, 0xC8),
        /* flag          */ QColor(0xF2, 0xA9, 0x4E),

        /* changeAdded            */ QColor(0x4C, 0xC2, 0x6A),
        /* changeAddedChip        */ QColor(0x12, 0x3A, 0x22),
        /* changeAddedChipText    */ QColor(0xA8, 0xE6, 0xB8),
        /* changeRemoved          */ QColor(0xF2, 0x76, 0x6B),
        /* changeRemovedChip      */ QColor(0x44, 0x19, 0x1A),
        /* changeRemovedChipText  */ QColor(0xF8, 0xB4, 0xAE),
        /* changeModified         */ QColor(0xF5, 0xA6, 0x23),
        /* changeModifiedHalo     */ QColor(0xF9, 0xAB, 0x00),
        /* changeModifiedChip     */ QColor(0x3F, 0x2A, 0x0B),
        /* changeModifiedChipText */ QColor(0xFB, 0xD3, 0x8D),
        /* changeMoved            */ QColor(0x9A, 0xA5, 0xB1),
        /* changeMovedChip        */ QColor(0x2A, 0x32, 0x3C),
        /* changeMovedChipText    */ QColor(0xD0, 0xD7, 0xDE),
        /* changeConflict         */ QColor(0xF0, 0x83, 0x4D),
        /* changeConflictChip     */ QColor(0x42, 0x20, 0x0F),
        /* changeConflictChipText */ QColor(0xFD, 0xC4, 0x9F),
        /* changeInfo             */ QColor(0x6A, 0xA8, 0xFF),
        /* changeInfoChip         */ QColor(0x12, 0x30, 0x5A),
        /* changeInfoChipText     */ QColor(0xB4, 0xD2, 0xFF),
    };
    return c;
}

/**
 * @brief Access the high-contrast light vocabulary (review A-21).
 * @details Chrome only: text and essential boundaries reach at least 7:1 and 3:1 on every
 *   surface, focus and selection are unmistakable; data colors (ramps, series) are untouched.
 * @return Immutable process-lifetime table reference.
 */
inline const ThemeColors &highContrastLightColors()
{
    static const ThemeColors c = {
        /* surfaceWindow */ QColor(0xFF, 0xFF, 0xFF),
        /* surfaceRaised */ QColor(0xFF, 0xFF, 0xFF),
        /* surfaceSunken */ QColor(0xF0, 0xF0, 0xF0),
        /* text          */ QColor(0x00, 0x00, 0x00),
        /* hintText      */ QColor(0x33, 0x33, 0x33),
        /* border        */ QColor(0x1A, 0x1A, 0x1A),

        /* accent        */ QColor(0x00, 0x40, 0xA0),
        /* accentText    */ QColor(0xFF, 0xFF, 0xFF),
        /* focusRing     */ QColor(0x00, 0x40, 0xA0),
        /* selectionFill */ QColor(0x00, 0x40, 0xA0),
        /* selectionText */ QColor(0xFF, 0xFF, 0xFF),

        /* error         */ QColor(0xA0, 0x00, 0x00),
        /* warning       */ QColor(0x5C, 0x43, 0x00),
        /* success       */ QColor(0x00, 0x5A, 0x1E),
        /* info          */ QColor(0x00, 0x40, 0xA0),

        /* bannerErrorBg   */ QColor(0xFF, 0xE5, 0xE5),
        /* bannerErrorFg   */ QColor(0x60, 0x00, 0x00),
        /* bannerSuccessBg */ QColor(0xE5, 0xFF, 0xE9),
        /* bannerSuccessFg */ QColor(0x00, 0x3A, 0x12),
        /* bannerInfoBg    */ QColor(0xE5, 0xEE, 0xFF),
        /* bannerInfoFg    */ QColor(0x00, 0x28, 0x5F),

        /* plotBackground */ QColor(0xFF, 0xFF, 0xFF),
        /* plotAxis       */ QColor(0x00, 0x00, 0x00),
        /* plotGrid       */ QColor(0x8C, 0x8C, 0x8C),
        /* plotConduit    */ QColor(0x00, 0x00, 0x00),
        /* plotNodeBar    */ QColor(0x00, 0x00, 0x00),
        /* plotNodeLabel  */ QColor(0x00, 0x00, 0x00),

        /* canvasSelectionHighlight */ QColor(0xC0, 0x00, 0xC0),

        /* controlBorder */ QColor(0x1A, 0x1A, 0x1A),
        /* accentSoft    */ QColor(0xE5, 0xEE, 0xFF),
        /* accentInk     */ QColor(0x00, 0x28, 0x5F),
        /* barSurface    */ QColor(0x00, 0x00, 0x00),
        /* barText       */ QColor(0xFF, 0xFF, 0xFF),
        /* flag          */ QColor(0x5C, 0x43, 0x00),

        /* changeAdded            */ QColor(0x00, 0x6B, 0x1F),
        /* changeAddedChip        */ QColor(0xE6, 0xF4, 0xEA),
        /* changeAddedChipText    */ QColor(0x00, 0x45, 0x0F),
        /* changeRemoved          */ QColor(0xB0, 0x00, 0x00),
        /* changeRemovedChip      */ QColor(0xFF, 0xE5, 0xE5),
        /* changeRemovedChipText  */ QColor(0x60, 0x00, 0x00),
        /* changeModified         */ QColor(0xA3, 0x4B, 0x00),
        /* changeModifiedHalo     */ QColor(0xF9, 0xAB, 0x00),
        /* changeModifiedChip     */ QColor(0xFF, 0xF0, 0xCC),
        /* changeModifiedChipText */ QColor(0x4D, 0x24, 0x00),
        /* changeMoved            */ QColor(0x4A, 0x4A, 0x4A),
        /* changeMovedChip        */ QColor(0xEE, 0xEE, 0xEE),
        /* changeMovedChipText    */ QColor(0x1A, 0x1A, 0x1A),
        /* changeConflict         */ QColor(0x9A, 0x34, 0x12),
        /* changeConflictChip     */ QColor(0xFF, 0xE0, 0xCC),
        /* changeConflictChipText */ QColor(0x5A, 0x1A, 0x00),
        /* changeInfo             */ QColor(0x00, 0x40, 0xA0),
        /* changeInfoChip         */ QColor(0xE5, 0xEE, 0xFF),
        /* changeInfoChipText     */ QColor(0x00, 0x28, 0x5F),
    };
    return c;
}

/**
 * @brief Access the high-contrast dark vocabulary (review A-21); see highContrastLightColors().
 * @return Immutable process-lifetime table reference.
 */
inline const ThemeColors &highContrastDarkColors()
{
    static const ThemeColors c = {
        /* surfaceWindow */ QColor(0x00, 0x00, 0x00),
        /* surfaceRaised */ QColor(0x0A, 0x0A, 0x0A),
        /* surfaceSunken */ QColor(0x00, 0x00, 0x00),
        /* text          */ QColor(0xFF, 0xFF, 0xFF),
        /* hintText      */ QColor(0xD0, 0xD0, 0xD0),
        /* border        */ QColor(0xE0, 0xE0, 0xE0),

        /* accent        */ QColor(0x66, 0xB3, 0xFF),
        /* accentText    */ QColor(0x00, 0x00, 0x00),
        /* focusRing     */ QColor(0xFF, 0xD5, 0x00),
        /* selectionFill */ QColor(0x66, 0xB3, 0xFF),
        /* selectionText */ QColor(0x00, 0x00, 0x00),

        /* error         */ QColor(0xFF, 0x70, 0x70),
        /* warning       */ QColor(0xFF, 0xD2, 0x4D),
        /* success       */ QColor(0x6E, 0xE6, 0x8A),
        /* info          */ QColor(0x66, 0xB3, 0xFF),

        /* bannerErrorBg   */ QColor(0x33, 0x00, 0x00),
        /* bannerErrorFg   */ QColor(0xFF, 0xC2, 0xC2),
        /* bannerSuccessBg */ QColor(0x00, 0x2B, 0x10),
        /* bannerSuccessFg */ QColor(0xB8, 0xF5, 0xC8),
        /* bannerInfoBg    */ QColor(0x00, 0x1F, 0x40),
        /* bannerInfoFg    */ QColor(0xC2, 0xDE, 0xFF),

        /* plotBackground */ QColor(0x00, 0x00, 0x00),
        /* plotAxis       */ QColor(0xFF, 0xFF, 0xFF),
        /* plotGrid       */ QColor(0x7A, 0x7A, 0x7A),
        /* plotConduit    */ QColor(0xFF, 0xFF, 0xFF),
        /* plotNodeBar    */ QColor(0xFF, 0xFF, 0xFF),
        /* plotNodeLabel  */ QColor(0xFF, 0xFF, 0xFF),

        /* canvasSelectionHighlight */ QColor(0xFF, 0x66, 0xFF),

        /* controlBorder */ QColor(0xE0, 0xE0, 0xE0),
        /* accentSoft    */ QColor(0x00, 0x1F, 0x40),
        /* accentInk     */ QColor(0xC2, 0xDE, 0xFF),
        /* barSurface    */ QColor(0x00, 0x00, 0x00),
        /* barText       */ QColor(0xFF, 0xFF, 0xFF),
        /* flag          */ QColor(0xFF, 0xD2, 0x4D),

        /* changeAdded            */ QColor(0x6E, 0xE6, 0x8A),
        /* changeAddedChip        */ QColor(0x00, 0x2B, 0x10),
        /* changeAddedChipText    */ QColor(0xB8, 0xF5, 0xC8),
        /* changeRemoved          */ QColor(0xFF, 0x70, 0x70),
        /* changeRemovedChip      */ QColor(0x33, 0x00, 0x00),
        /* changeRemovedChipText  */ QColor(0xFF, 0xC2, 0xC2),
        /* changeModified         */ QColor(0xFF, 0xB0, 0x00),
        /* changeModifiedHalo     */ QColor(0xFF, 0xD2, 0x4D),
        /* changeModifiedChip     */ QColor(0x33, 0x22, 0x00),
        /* changeModifiedChipText */ QColor(0xFF, 0xE1, 0x99),
        /* changeMoved            */ QColor(0xC0, 0xC0, 0xC0),
        /* changeMovedChip        */ QColor(0x26, 0x26, 0x26),
        /* changeMovedChipText    */ QColor(0xF0, 0xF0, 0xF0),
        /* changeConflict         */ QColor(0xFF, 0x9A, 0x5C),
        /* changeConflictChip     */ QColor(0x33, 0x14, 0x00),
        /* changeConflictChipText */ QColor(0xFF, 0xD0, 0xB0),
        /* changeInfo             */ QColor(0x66, 0xB3, 0xFF),
        /* changeInfoChip         */ QColor(0x00, 0x1F, 0x40),
        /* changeInfoChipText     */ QColor(0xC2, 0xDE, 0xFF),
    };
    return c;
}

} // namespace openswmmvis::ui

#endif // THEMETOKENS_H
