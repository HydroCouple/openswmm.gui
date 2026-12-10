/**
 * @file      culvertcodes.h
 * @brief     docs/ATTRIBUTE_EDITOR_WIRING_PLAN_2026-06-04.md Phase 0 — single source of truth for
 *            the FHWA HDS-5 culvert inlet-geometry codes (1..57; 0 = no culvert / no inlet
 *            control).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * docs/ATTRIBUTE_EDITOR_WIRING_PLAN_2026-06-04.md Phase 0 — single
 * source of truth for the FHWA HDS-5 culvert inlet-geometry codes
 * (1..57; 0 = no culvert / no inlet control). Transcribed from the
 * legacy selector tree in `SWMM-GUI/Epaswmm5/Dculvert.dfm` so the
 * Property Browser combobox, the Attribute Table enum column, and any
 * future UI all show the same labels.
 *
 * Labels are deliberately ASCII-only: a previous revision routed
 * UTF-8 literals through `QString::fromLatin1`, baking mojibake into
 * the culvert combobox (see plan §2, encoding hygiene rule).
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef CULVERTCODES_H
#define CULVERTCODES_H

#include <QString>
#include <vector>

/*! One HDS-5 culvert code entry. `group` is the shape/material
 *  heading the legacy tree filed the code under. */
struct CulvertCodeInfo {
    int code;          ///< 1..57 (HDS-5 chart code); 0 entry not stored here
    const char *group; ///< Shape / material group (ASCII)
    const char *label; ///< Inlet-edge description (ASCII)
};

/*! All 57 codes in ascending order (code 0 "(none)" is NOT included —
 *  callers prepend it so they control its wording).
 * @return Borrowed immutable process-lifetime table; callers must not delete or modify its entries.
 */
[[nodiscard]] const std::vector<CulvertCodeInfo> &culvertCodes();

/*! Short display label for a code, for example
 *  "3) Circular Concrete: Groove end projecting". Returns "(none)"
 *  for code <= 0 and "Code N" for an unknown positive code.
 * @param[in] code HDS-5 selector: 1..57 is known, nonpositive means no culvert.
 * @return Descriptive ASCII-derived label, none for nonpositive values, or Code N for an unknown positive selector.
 */
[[nodiscard]] QString culvertCodeLabel(int code);

/*! Barrel the code's HDS-5 chart is for. */
enum class CulvertBarrel { Circular, Box, HorizontalEllipse, VerticalEllipse, PipeArch, Arch };

/*! Barrel material. */
enum class CulvertMaterial { Concrete, CorrugatedMetal };

/*! How the inlet ends at the embankment. */
enum class CulvertEnd {
    Headwall,        ///< vertical wall around a flush barrel end
    Projecting,      ///< barrel sticks out of the fill
    Mitered,         ///< barrel cut to the fill slope
    FlaredWingwalls, ///< headwall with wingwalls flared at an angle
    SkewedHeadwall,  ///< headwall at an angle to the barrel
    TaperedThroat,   ///< enlarged face tapering to a throat (side-tapered pipe inlet)
    SideTapered,     ///< box inlet with tapered side walls
    SlopeTapered     ///< box inlet with tapered side walls and a throat depression
};

/*! Treatment of the inlet edge. */
enum class CulvertEdge { Square, Groove, Bevel, Chamfer, ThinWall, ThickWall };

/*! How the wingwall flare angle is given. */
enum class CulvertFlare {
    None,  ///< no wingwalls
    Fixed, ///< one angle (flareFromDeg)
    Range, ///< any angle from flareFromDeg to flareToDeg
    Either ///< flareFromDeg or flareToDeg
};

/*! HDS-5 source and inlet geometry of one culvert code: what the culvert code editor describes
 *  and draws. Charts and nomograph scales are from FHWA HDS-5, 3rd ed. (FHWA-HIF-12-026, 2012),
 *  Appendix A, Table A.1 (current charts) and Table A.2 (discontinued charts, published in the
 *  2005 2nd edition); every code's coefficients in the engine (Culvert.cpp) match its row. */
struct CulvertInletInfo {
    int code;          ///< 1..57, as in culvertCodes()
    const char *chart; ///< HDS-5 chart, for example "1" or "16-19"
    const char *scale; ///< nomograph scale, "1".."5", "A" or "B"
    bool discontinued; ///< chart from Table A.2 (in HDS-5 2nd edition only)
    CulvertBarrel barrel;
    CulvertMaterial material;
    CulvertEnd end;
    CulvertEdge edge;
    double edgeAngleDeg; ///< bevel angle, 0 when not beveled
    CulvertFlare flare = CulvertFlare::None;
    double flareFromDeg = 0; ///< wingwall flare from the barrel side walls: 0 straight, 90 in line
    double flareToDeg = 0;
    double skewFromDeg = 0; ///< headwall or barrel skew, 0 when square
    double skewToDeg = 0;
    bool topBevel = false;        ///< bevel or chamfer at the top edge only
    bool offsetWingwalls = false; ///< wingwalls set back from the barrel edge
    bool roughThroat = false;     ///< rough (corrugated) tapered throat
};

/*! All 57 inlets, in code order, one per entry of culvertCodes().
 * @return Borrowed immutable process-lifetime table. */
[[nodiscard]] const std::vector<CulvertInletInfo> &culvertInlets();

/*! @return The inlet of @p code, or nullptr for 0 and unknown codes. */
[[nodiscard]] const CulvertInletInfo *culvertInlet(int code);

/*! Whether @p code's HDS-5 chart is for a barrel like a conduit of engine cross-section shape
 *  @p xsectShape (SWMM_XSECT_*): circular (CIRCULAR, FILLED_CIRCULAR, FORCE_MAIN) codes 1-8 and
 *  48-49; box (RECT_CLOSED) 9-29 and 53-57; HORIZ_ELLIPSE 30-32; VERT_ELLIPSE 33-35; ARCH 36-47;
 *  and the face-control tapered inlets 50-52 every non-rectangular one of these (HDS-5 chart 56,
 *  "non-rectangular section only"). Any other shape suits no code.
 * @return False for code 0, unknown codes and shapes no chart covers. */
[[nodiscard]] bool culvertCodeSuitsShape(int code, int xsectShape);

#endif // CULVERTCODES_H
