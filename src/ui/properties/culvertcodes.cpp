/**
 * @file      culvertcodes.cpp
 * @brief     docs/ATTRIBUTE_EDITOR_WIRING_PLAN_2026-06-04.md Phase 0 — single source of truth for
 *            the FHWA HDS-5 culvert inlet-geometry codes (1..57; 0 = no culvert / no inlet
 *            control).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Phase 0 of docs/ATTRIBUTE_EDITOR_WIRING_PLAN_2026-06-04.md.
 * Codes/groups/labels transcribed 1:1 from the legacy selector tree
 * (`SWMM-GUI/Epaswmm5/Dculvert.dfm`, TreeView1 NodeData). Three
 * deviations from the legacy text, all deliberate:
 *   - code 11 reads "0 deg. wingwall flares" (the legacy string lost
 *     the leading "0"; HDS-5 chart 11 is the straight-sides 0-deg case);
 *   - code 12 reads "0.043D" and code 22 "18.4 deg" (the legacy strings
 *     had "0.43D" and "8.4 deg"; HDS-5 3rd ed. Table A.1 gives d = .043D
 *     and 18.4 deg, as do the engine's comments);
 *   - em-dashes/quotes normalized to ASCII (encoding hygiene rule).
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/properties/culvertcodes.h"

#include <QCoreApplication>

#include <openswmm/engine/openswmm_links.h>

const std::vector<CulvertCodeInfo> &culvertCodes()
{
    static const std::vector<CulvertCodeInfo> s_codes = {
        {1, "Circular Concrete", "Square edge with headwall"},
        {2, "Circular Concrete", "Groove end with headwall"},
        {3, "Circular Concrete", "Groove end projecting"},
        {4, "Circular Corrugated Metal Pipe", "Headwall"},
        {5, "Circular Corrugated Metal Pipe", "Mitered to slope"},
        {6, "Circular Corrugated Metal Pipe", "Projecting"},
        {7, "Circular, Beveled Ring Entrance", "45 deg. bevels"},
        {8, "Circular, Beveled Ring Entrance", "33.7 deg. bevels"},
        {9, "Rectangular Box; Flared Wingwalls", "30-75 deg. wingwall flares"},
        {10, "Rectangular Box; Flared Wingwalls", "90 or 15 deg. wingwall flares"},
        {11, "Rectangular Box; Flared Wingwalls", "0 deg. wingwall flares (straight sides)"},
        {12, "Rectangular Box; Flared Wingwalls and Top Edge Bevel",
         "45 deg flare; 0.043D top edge bevel"},
        {13, "Rectangular Box; Flared Wingwalls and Top Edge Bevel",
         "18-33.7 deg. flare; 0.083D top edge bevel"},
        {14, "Rectangular Box, 90-deg Headwall, Chamfered / Beveled Inlet Edges",
         "Chamfered 3/4-in."},
        {15, "Rectangular Box, 90-deg Headwall, Chamfered / Beveled Inlet Edges",
         "Beveled 1/2-in/ft at 45 deg (1:1)"},
        {16, "Rectangular Box, 90-deg Headwall, Chamfered / Beveled Inlet Edges",
         "Beveled 1-in/ft at 33.7 deg (1:1.5)"},
        {17, "Rectangular Box, Skewed Headwall, Chamfered / Beveled Inlet Edges",
         "3/4\" chamfered edge, 45 deg skewed headwall"},
        {18, "Rectangular Box, Skewed Headwall, Chamfered / Beveled Inlet Edges",
         "3/4\" chamfered edge, 30 deg skewed headwall"},
        {19, "Rectangular Box, Skewed Headwall, Chamfered / Beveled Inlet Edges",
         "3/4\" chamfered edge, 15 deg skewed headwall"},
        {20, "Rectangular Box, Skewed Headwall, Chamfered / Beveled Inlet Edges",
         "45 deg beveled edge, 10-45 deg skewed headwall"},
        {21, "Rectangular Box, Non-offset Flared Wingwalls, 3/4\" Chamfer at Top of Inlet",
         "45 deg (1:1) wingwall flare"},
        {22, "Rectangular Box, Non-offset Flared Wingwalls, 3/4\" Chamfer at Top of Inlet",
         "18.4 deg (3:1) wingwall flare"},
        {23, "Rectangular Box, Non-offset Flared Wingwalls, 3/4\" Chamfer at Top of Inlet",
         "18.4 deg (3:1) wingwall flare, 30 deg inlet skew"},
        {24, "Rectangular Box, Offset Flared Wingwalls, Beveled Edge at Inlet Top",
         "45 deg (1:1) flare, 0.042D top edge bevel"},
        {25, "Rectangular Box, Offset Flared Wingwalls, Beveled Edge at Inlet Top",
         "33.7 deg (1.5:1) flare, 0.083D top edge bevel"},
        {26, "Rectangular Box, Offset Flared Wingwalls, Beveled Edge at Inlet Top",
         "18.4 deg (3:1) flare, 0.083D top edge bevel"},
        {27, "Corrugated Metal Box", "90 deg headwall"},
        {28, "Corrugated Metal Box", "Thick wall projecting"},
        {29, "Corrugated Metal Box", "Thin wall projecting"},
        {30, "Horizontal Ellipse Concrete", "Square edge with headwall"},
        {31, "Horizontal Ellipse Concrete", "Grooved end with headwall"},
        {32, "Horizontal Ellipse Concrete", "Grooved end projecting"},
        {33, "Vertical Ellipse Concrete", "Square edge with headwall"},
        {34, "Vertical Ellipse Concrete", "Grooved end with headwall"},
        {35, "Vertical Ellipse Concrete", "Grooved end projecting"},
        {36, "Pipe Arch, 18\" Corner Radius, Corrugated Metal", "90 deg headwall"},
        {37, "Pipe Arch, 18\" Corner Radius, Corrugated Metal", "Mitered to slope"},
        {38, "Pipe Arch, 18\" Corner Radius, Corrugated Metal", "Projecting"},
        {39, "Pipe Arch, 18\" Corner Radius, Corrugated Metal", "Projecting"},
        {40, "Pipe Arch, 18\" Corner Radius, Corrugated Metal", "No bevels"},
        {41, "Pipe Arch, 18\" Corner Radius, Corrugated Metal", "33.7 deg bevels"},
        {42, "Pipe Arch, 31\" Corner Radius, Corrugated Metal", "Projecting"},
        {43, "Pipe Arch, 31\" Corner Radius, Corrugated Metal", "No bevels"},
        {44, "Pipe Arch, 31\" Corner Radius, Corrugated Metal", "33.7 deg. bevels"},
        {45, "Arch, Corrugated Metal", "90 deg headwall"},
        {46, "Arch, Corrugated Metal", "Mitered to slope"},
        {47, "Arch, Corrugated Metal", "Thin wall projecting"},
        {48, "Circular Culvert", "Smooth tapered inlet throat"},
        {49, "Circular Culvert", "Rough tapered inlet throat"},
        {50, "Elliptical Inlet Face", "Tapered inlet, beveled edges"},
        {51, "Elliptical Inlet Face", "Tapered inlet, square edges"},
        {52, "Elliptical Inlet Face", "Tapered inlet, thin edge projecting"},
        {53, "Rectangular Concrete", "Tapered inlet throat"},
        {54, "Rectangular Concrete", "Side tapered, less favorable edges"},
        {55, "Rectangular Concrete", "Side tapered, more favorable edges"},
        {56, "Rectangular Concrete", "Slope tapered, less favorable edges"},
        {57, "Rectangular Concrete", "Slope tapered, more favorable edges"},
    };
    return s_codes;
}

QString culvertCodeLabel(int code)
{
    if (code <= 0)
        return QCoreApplication::translate("CulvertCodes", "(none)");
    for (const CulvertCodeInfo &c : culvertCodes()) {
        if (c.code == code)
            return QStringLiteral("%1) %2: %3")
                .arg(code)
                .arg(QString::fromUtf8(c.group), QString::fromUtf8(c.label));
    }
    return QCoreApplication::translate("CulvertCodes", "Code %1").arg(code);
}

namespace
{
using B = CulvertBarrel;
using E = CulvertEnd;
using F = CulvertFlare;
using G = CulvertEdge;
constexpr CulvertMaterial kConc = CulvertMaterial::Concrete;
constexpr CulvertMaterial kCm = CulvertMaterial::CorrugatedMetal;
constexpr bool kA1 = false; ///< chart in HDS-5 3rd ed. Table A.1
constexpr bool kA2 = true;  ///< discontinued chart, Table A.2 (2nd edition)
constexpr int kTopEdge = 1; ///< bevel or chamfer on the top edge only
constexpr int kOffset = 2;  ///< wingwalls set back from the barrel edge

CulvertInletInfo inlet(int code, const char *chart, const char *scale, bool discontinued,
                       CulvertBarrel barrel, CulvertMaterial material, CulvertEnd end,
                       CulvertEdge edge, double edgeAngleDeg = 0)
{
    return {code, chart, scale, discontinued, barrel, material, end, edge, edgeAngleDeg};
}

/*! A concrete box with flared wingwalls (charts 8, 9, 12, 13). */
CulvertInletInfo boxWings(int code, const char *chart, const char *scale, CulvertEdge edge,
                          CulvertFlare flare, double fromDeg, double toDeg, int flags = 0)
{
    CulvertInletInfo i = inlet(code, chart, scale, kA1, B::Box, kConc, E::FlaredWingwalls, edge);
    i.flare = flare;
    i.flareFromDeg = fromDeg;
    i.flareToDeg = toDeg;
    i.topBevel = flags & kTopEdge;
    i.offsetWingwalls = flags & kOffset;
    return i;
}

/*! A concrete box behind a skewed headwall (chart 11). */
CulvertInletInfo boxSkew(int code, const char *scale, CulvertEdge edge, double edgeAngleDeg,
                         double fromDeg, double toDeg)
{
    CulvertInletInfo i =
        inlet(code, "11", scale, kA1, B::Box, kConc, E::SkewedHeadwall, edge, edgeAngleDeg);
    i.skewFromDeg = fromDeg;
    i.skewToDeg = toDeg;
    return i;
}

CulvertInletInfo skewed(CulvertInletInfo i, double deg)
{
    i.skewFromDeg = i.skewToDeg = deg;
    return i;
}

CulvertInletInfo roughThroat(CulvertInletInfo i)
{
    i.roughThroat = true;
    return i;
}
} // namespace

// HDS-5 3rd ed. (FHWA-HIF-12-026, 2012), Appendix A: Table A.1 for the current charts, Table A.2
// for the discontinued ones (2nd edition). Every code's form, K, M, c and Y in the engine's
// Culvert.cpp equal its row here. End, edge and angles are read from the inlet descriptions;
// "more favorable edges" are bevels (HDS-5 3.4.2: "beveled edges or other favorable edge
// conditions").
const std::vector<CulvertInletInfo> &culvertInlets()
{
    static const std::vector<CulvertInletInfo> s_inlets = {
        inlet(1, "1", "1", kA1, B::Circular, kConc, E::Headwall, G::Square),
        inlet(2, "1", "2", kA1, B::Circular, kConc, E::Headwall, G::Groove),
        inlet(3, "1", "3", kA1, B::Circular, kConc, E::Projecting, G::Groove),
        inlet(4, "2", "1", kA1, B::Circular, kCm, E::Headwall, G::Square),
        inlet(5, "2", "2", kA1, B::Circular, kCm, E::Mitered, G::ThinWall),
        inlet(6, "2", "3", kA1, B::Circular, kCm, E::Projecting, G::ThinWall),
        inlet(7, "3", "A", kA1, B::Circular, kConc, E::Headwall, G::Bevel, 45),
        inlet(8, "3", "B", kA1, B::Circular, kConc, E::Headwall, G::Bevel, 33.7),
        boxWings(9, "8", "1", G::Square, F::Range, 30, 75),
        boxWings(10, "8", "2", G::Square, F::Either, 15, 90),
        boxWings(11, "8", "3", G::Square, F::Fixed, 0, 0),
        boxWings(12, "9", "1", G::Bevel, F::Fixed, 45, 45, kTopEdge),
        boxWings(13, "9", "2", G::Bevel, F::Range, 18, 33.7, kTopEdge),
        inlet(14, "10", "1", kA1, B::Box, kConc, E::Headwall, G::Chamfer),
        inlet(15, "10", "2", kA1, B::Box, kConc, E::Headwall, G::Bevel, 45),
        inlet(16, "10", "3", kA1, B::Box, kConc, E::Headwall, G::Bevel, 33.7),
        boxSkew(17, "1", G::Chamfer, 0, 45, 45),
        boxSkew(18, "2", G::Chamfer, 0, 30, 30),
        boxSkew(19, "3", G::Chamfer, 0, 15, 15),
        boxSkew(20, "4", G::Bevel, 45, 10, 45),
        boxWings(21, "12", "1", G::Chamfer, F::Fixed, 45, 45, kTopEdge),
        boxWings(22, "12", "2", G::Chamfer, F::Fixed, 18.4, 18.4, kTopEdge),
        skewed(boxWings(23, "12", "3", G::Chamfer, F::Fixed, 18.4, 18.4, kTopEdge), 30),
        boxWings(24, "13", "1", G::Bevel, F::Fixed, 45, 45, kTopEdge | kOffset),
        boxWings(25, "13", "2", G::Bevel, F::Fixed, 33.7, 33.7, kTopEdge | kOffset),
        boxWings(26, "13", "3", G::Bevel, F::Fixed, 18.4, 18.4, kTopEdge | kOffset),
        inlet(27, "16-19", "2", kA2, B::Box, kCm, E::Headwall, G::Square),
        inlet(28, "16-19", "3", kA2, B::Box, kCm, E::Projecting, G::ThickWall),
        inlet(29, "16-19", "5", kA2, B::Box, kCm, E::Projecting, G::ThinWall),
        inlet(30, "29", "1", kA2, B::HorizontalEllipse, kConc, E::Headwall, G::Square),
        inlet(31, "29", "2", kA2, B::HorizontalEllipse, kConc, E::Headwall, G::Groove),
        inlet(32, "29", "3", kA2, B::HorizontalEllipse, kConc, E::Projecting, G::Groove),
        inlet(33, "30", "1", kA2, B::VerticalEllipse, kConc, E::Headwall, G::Square),
        inlet(34, "30", "2", kA2, B::VerticalEllipse, kConc, E::Headwall, G::Groove),
        inlet(35, "30", "3", kA2, B::VerticalEllipse, kConc, E::Projecting, G::Groove),
        inlet(36, "34", "1", kA2, B::PipeArch, kCm, E::Headwall, G::Square),
        inlet(37, "34", "2", kA2, B::PipeArch, kCm, E::Mitered, G::ThinWall),
        inlet(38, "34", "3", kA2, B::PipeArch, kCm, E::Projecting, G::ThinWall),
        inlet(39, "35", "1", kA2, B::PipeArch, kCm, E::Projecting, G::ThinWall),
        inlet(40, "35", "2", kA2, B::PipeArch, kCm, E::Headwall, G::Square),
        inlet(41, "35", "3", kA2, B::PipeArch, kCm, E::Headwall, G::Bevel, 33.7),
        inlet(42, "36", "1", kA2, B::PipeArch, kCm, E::Projecting, G::ThinWall),
        inlet(43, "36", "2", kA2, B::PipeArch, kCm, E::Headwall, G::Square),
        inlet(44, "36", "3", kA2, B::PipeArch, kCm, E::Headwall, G::Bevel, 33.7),
        inlet(45, "41-43", "1", kA2, B::Arch, kCm, E::Headwall, G::Square),
        inlet(46, "41-43", "2", kA2, B::Arch, kCm, E::Mitered, G::ThinWall),
        inlet(47, "41-43", "3", kA2, B::Arch, kCm, E::Projecting, G::ThinWall),
        inlet(48, "55", "1", kA1, B::Circular, kConc, E::TaperedThroat, G::Square),
        roughThroat(inlet(49, "55", "2", kA1, B::Circular, kConc, E::TaperedThroat, G::Square)),
        inlet(50, "56", "1", kA1, B::Circular, kConc, E::TaperedThroat, G::Bevel),
        inlet(51, "56", "2", kA1, B::Circular, kConc, E::TaperedThroat, G::Square),
        inlet(52, "56", "3", kA1, B::Circular, kConc, E::TaperedThroat, G::ThinWall),
        inlet(53, "57", "1", kA1, B::Box, kConc, E::TaperedThroat, G::Square),
        inlet(54, "58", "1", kA1, B::Box, kConc, E::SideTapered, G::Square),
        inlet(55, "58", "2", kA1, B::Box, kConc, E::SideTapered, G::Bevel),
        inlet(56, "59", "1", kA1, B::Box, kConc, E::SlopeTapered, G::Square),
        inlet(57, "59", "2", kA1, B::Box, kConc, E::SlopeTapered, G::Bevel),
    };
    return s_inlets;
}

const CulvertInletInfo *culvertInlet(int code)
{
    const auto &inlets = culvertInlets();
    if (code < 1 || code > int(inlets.size()))
        return nullptr;
    return &inlets[size_t(code - 1)];
}

bool culvertCodeSuitsShape(int code, int xsectShape)
{
    const CulvertInletInfo *inlet = culvertInlet(code);
    if (!inlet)
        return false;
    const bool circular = xsectShape == SWMM_XSECT_CIRCULAR ||
                          xsectShape == SWMM_XSECT_FILLED_CIRCULAR ||
                          xsectShape == SWMM_XSECT_FORCE_MAIN;
    // HDS-5 chart 56: face control for side-tapered inlets to pipe culverts, "non-rectangular
    // section only".
    if (qstrcmp(inlet->chart, "56") == 0)
        return circular || xsectShape == SWMM_XSECT_HORIZ_ELLIPSE ||
               xsectShape == SWMM_XSECT_VERT_ELLIPSE || xsectShape == SWMM_XSECT_ARCH;
    switch (inlet->barrel) {
    case CulvertBarrel::Circular:
        return circular;
    case CulvertBarrel::Box:
        return xsectShape == SWMM_XSECT_RECT_CLOSED;
    case CulvertBarrel::HorizontalEllipse:
        return xsectShape == SWMM_XSECT_HORIZ_ELLIPSE;
    case CulvertBarrel::VerticalEllipse:
        return xsectShape == SWMM_XSECT_VERT_ELLIPSE;
    case CulvertBarrel::PipeArch:
    case CulvertBarrel::Arch:
        return xsectShape == SWMM_XSECT_ARCH;
    }
    return false;
}
