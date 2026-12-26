#version 440

// 3D globe viewer P4.8 (R26): links at their inverts and node bodies as solids. One instance per
// piece (network_line.vert's layout); six vertices make a quad in device pixels around the
// piece's projection, and the fragment shader intersects the eye ray with the capsule (a link:
// a sphere at each end, so a bent pipe is one continuous tube) or the upright flat-ended
// cylinder (a node's body, caps 4), writes its depth and lights it. The pass draws them once
// into the network's own color and depth layer (R27), nearest piece first by the depth test.
//
// Heights are exaggerated and the section with them: the solid is intersected in a space
// squashed along the zenith by the exaggeration, where it is round and as wide as the model
// says. A piece without a section (a pump, an outlet, a stem) or thinner on the screen than its
// symbol is a wire of the symbol's pixel width at the axis's depth.
//
// A selected piece is painted in its selection color with the selection's casing; the others
// wear the contrast casing (R19) outside their own edge.
//
// Pipe fullness (owner 2026-12-09): a tube whose water is drawn is see-through, at its wall's
// opacity; the pass draws the opaque pieces (exposure.y 0) apart from the see-through ones (1 and
// 2: their depth and color passes), so each instance is drawn by its own group only.
//
// N1: a link's section (NetworkSegment::section): a box, a trough open at its top
// or an elliptic tube as wide as the section, the box and trough run on past a bend's vertex to
// the mitre with the next piece; the quad spans the section's half diagonal and the run-ons.

layout(location = 0) in vec3 pointA;        // start, relative to the chunk anchor
layout(location = 1) in vec3 pointB;        // end
layout(location = 2) in vec4 color;         // straight RGBA
layout(location = 3) in vec4 selectedColor; // straight RGBA
layout(location = 4) in vec4 widths;        // width, selected width (logical px), caps (4: a body, 5: a stem), unused
layout(location = 5) in float selected;     // 1 when the piece's feature is selected
layout(location = 6) in float tube;         // diameter, meters; 0: a wire
layout(location = 7) in vec4 resultColor;   // straight RGBA from the results; alpha 0: color
layout(location = 8) in float wall;         // a see-through tube's opacity; 0: opaque
layout(location = 9) in vec3 section;       // N1: kind (0 round, 1 box, 2 trough, 3 elliptic),
                                            // width (a trough's top), a trough's floor (m)
layout(location = 10) in vec2 runOn;        // N1: a box's or trough's run-on past a and b, m

layout(location = 0) out vec2 ndc;           // the fragment's normalized device position
layout(location = 1) out vec2 local;         // device px: along from a, across from the axis
layout(location = 2) flat out vec3 solidA;   // start, squashed view space
layout(location = 3) flat out vec3 solidB;   // end
layout(location = 4) flat out vec4 paint;    // straight RGBA
layout(location = 5) flat out vec4 casing;   // straight RGBA
layout(location = 6) flat out vec4 dims;     // radius (m), wire half width, casing width (device px), body (1)
layout(location = 7) flat out float lengthPx; // the axis on the screen, device px
layout(location = 8) flat out vec4 shape;     // N1: kind, width, floor (m), -
layout(location = 9) flat out vec2 ends;      // N1: the run-ons past a and b, m

layout(std140, binding = 0) uniform Solid {
    mat4 viewFromAnchor; // eye space from the chunk's anchor frame
    mat4 projection;     // clip from eye space, with the backend's corrections
    vec4 viewport;       // device width, device height, device pixel ratio, meters per device
                         // px (per meter of distance in perspective)
    vec4 up;             // the zenith in eye space; 1 - 1 / exaggeration
    vec4 style;          // selection casing width, contrast casing width (logical px), contrast
                         // casing alpha (of the paint's), orthographic (1)
    vec4 depth;          // window depth = x * ndc depth + y; least clip w drawn; R33's least
                         // screen size, device px (0: everything drawn)
    vec4 light;          // R30: the sun in eye space (xyz), Lambert share of the shading
    vec4 exposure;       // R38: the sun's brightness on the lit solids; the group drawn (0 the
                         // opaque pieces, 1 and 2 the see-through walls), -, -
} solid;

out gl_PerVertex { vec4 gl_Position; };

const vec2 kCorner[6] = vec2[6](vec2(0.0, -1.0), vec2(1.0, -1.0), vec2(1.0, 1.0),
                                vec2(0.0, -1.0), vec2(1.0, 1.0), vec2(0.0, 1.0));

// OpenSWMM::Render::selectionCasingColor: near-black or white, whichever contrasts more.
vec3 casingFor(vec3 c)
{
    vec3 linear = mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c));
    float luminance = dot(linear, vec3(0.2126, 0.7152, 0.0722));
    float againstNearBlack = (luminance + 0.05) / (0.0124 + 0.05);
    float againstWhite = 1.05 / (luminance + 0.05);
    return againstNearBlack >= againstWhite ? vec3(29.0, 29.0, 31.0) / 255.0 : vec3(1.0);
}

vec3 squash(vec3 p)
{
    return p - solid.up.w * dot(p, solid.up.xyz) * solid.up.xyz;
}

void fold()
{
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    ndc = vec2(0.0);
    local = vec2(0.0);
    solidA = vec3(0.0);
    solidB = vec3(0.0);
    paint = vec4(0.0);
    casing = vec4(0.0);
    dims = vec4(0.0);
    lengthPx = 0.0;
    shape = vec4(0.0);
    ends = vec2(0.0);
}

// Device pixels a meter spans at a point of clip w (perspective: w is the distance).
float pixelsPerMeter(float w)
{
    return 1.0 / (solid.viewport.w * (solid.style.w > 0.5 ? 1.0 : max(w, 1e-6)));
}

void main()
{
    bool translucent = wall > 0.0;
    if (translucent != (solid.exposure.y > 0.5)) {
        fold();
        return;
    }
    bool isSelected = selected > 0.5;
    vec4 c = isSelected ? selectedColor : (resultColor.a > 0.0 ? resultColor : color);
    if (c.a <= 0.0) {
        fold();
        return;
    }
    vec3 viewA = (solid.viewFromAnchor * vec4(pointA, 1.0)).xyz;
    vec3 viewB = (solid.viewFromAnchor * vec4(pointB, 1.0)).xyz;
    vec4 clipA = solid.projection * vec4(viewA, 1.0);
    vec4 clipB = solid.projection * vec4(viewB, 1.0);
    // The quad keeps to the part in front of the near plane (perspective only).
    float leastW = solid.depth.z;
    if (clipA.w < leastW && clipB.w < leastW) {
        fold();
        return;
    }
    if (clipA.w < leastW)
        clipA = mix(clipA, clipB, (leastW - clipA.w) / (clipB.w - clipA.w));
    else if (clipB.w < leastW)
        clipB = mix(clipB, clipA, (leastW - clipB.w) / (clipA.w - clipB.w));

    vec2 halfSize = 0.5 * solid.viewport.xy;
    vec2 screenA = clipA.xy / clipA.w * halfSize;
    vec2 screenB = clipB.xy / clipB.w * halfSize;
    vec2 axis = screenB - screenA;
    float len = length(axis);
    // R33: an unselected body or stem under a device pixel whole is not drawn.
    if (solid.depth.w > 0.0 && widths.z > 3.5 && !isSelected &&
        max(len, tube * pixelsPerMeter(min(clipA.w, clipB.w))) < solid.depth.w) {
        fold();
        return;
    }
    vec2 along = len > 1e-4 ? axis / len : vec2(1.0, 0.0);
    vec2 across = vec2(-along.y, along.x);

    float dpr = solid.viewport.z;
    float wire = 0.5 * (isSelected ? widths.y : widths.x) * dpr;
    float radius = 0.5 * tube;
    // What the solid can span on the screen: its radius (N1: its section's half diagonal and
    // run-ons), stretched by the exaggeration, and a margin for the perspective's bulge.
    bool sectioned = section.x > 0.5 && radius > 0.0 && widths.z < 3.5;
    float extent = sectioned ? length(vec2(0.5 * section.y, radius)) + max(runOn.x, runOn.y)
                             : radius;
    float bound = 1.3 * extent * max(1.0, 1.0 / (1.0 - min(solid.up.w, 0.95)));
    float casingWidth = (isSelected ? solid.style.x : solid.style.y) * dpr;

    vec2 corner = kCorner[gl_VertexIndex % 6];
    bool atB = corner.x > 0.5;
    float reach = max(wire, bound * pixelsPerMeter(atB ? clipB.w : clipA.w)) + casingWidth + 1.5;
    float u = atB ? len + reach : -reach;
    float v = corner.y * reach;
    vec2 screen = screenA + along * u + across * v;

    gl_Position = vec4(screen / halfSize, 0.5, 1.0); // the fragment writes the depth
    ndc = screen / halfSize;
    local = vec2(u, v);
    solidA = squash(viewA);
    solidB = squash(viewB);
    // The casing keeps the wall's outline at the pipe's own alpha.
    paint = translucent ? vec4(c.rgb, c.a * wall) : c;
    casing = vec4(casingFor(c.rgb), isSelected ? c.a : solid.style.z * c.a);
    dims = vec4(radius, wire, casingWidth, widths.z > 3.5 ? 1.0 : 0.0);
    lengthPx = len;
    shape = sectioned ? vec4(section, 0.0) : vec4(0.0);
    ends = sectioned ? runOn : vec2(0.0);
}
