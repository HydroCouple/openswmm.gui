#version 440

// 3D globe viewer P4a: links and subcatchment outlines (include/scene/networkpass.h). One instance
// per straight piece; six vertices make a quad around it in device pixels, so a line keeps its
// width at any range. The quad is built after the projection and drawn with w = 1: the varyings
// are then linear on the screen, and so is the depth, which along a projected line is.
//
// Pieces whose feature is not in this pass (selected or not) fold to a point off the screen.
//
// P4.4: a tube (a link at its axis with a terrain) is at least as wide as its diameter at each
// end's distance, so a receding pipe narrows; the fragment shader shades it as a cylinder.
//
// P4.7 (R19): the casing pass draws each unselected piece wider by the casing, flat, in the
// contrast color of its paint; the paint pass then draws over it.
//
// PF8: a piece's stroke is its pattern code (Qt::PenStyle's) and dash cap; a results row's dash
// flag replaces the code. The fragment shader draws Qt's exact patterns. PF9: code 6 (custom) is
// the piece's own list; each code's lengths go on to the fragment shader.

layout(location = 0) in vec3 pointA;        // start, relative to the chunk anchor
layout(location = 1) in vec3 pointB;        // end
layout(location = 2) in vec4 color;         // straight RGBA
layout(location = 3) in vec4 selectedColor; // straight RGBA
layout(location = 4) in vec4 widths;        // width, selected width (logical px), caps (1 at a, 2 at b; 4 a body, 5 a stem), on the surface (1)
layout(location = 5) in float selected;     // 1 when the piece's feature is selected
layout(location = 6) in float tube;         // a tube's diameter, meters; 0: a line
layout(location = 7) in vec4 resultColor;   // P4.6a: straight RGBA from the results; alpha 0: color
layout(location = 8) in float dash;         // B3: dash period, logical px (4/7 on); 0: solid
layout(location = 9) in vec2 stroke;        // PF8: pattern code (0: B3's 4/7), dash cap
layout(location = 10) in vec4 customA;      // PF9: a custom list's first two pairs (line widths)
layout(location = 11) in float resultWidth; // C3: logical px from the results; 0: widths.x
layout(location = 12) in float resultDash;  // C3: Qt::PenStyle code from the results; < 0: dash
layout(location = 13) in vec4 customB;      // PF9: its last two pairs; zeros after the last

layout(location = 0) out vec2 local;          // device px: along from a, across from the axis
layout(location = 1) flat out vec4 paint;     // straight RGBA
layout(location = 2) flat out vec4 casing;    // straight RGBA, under the selection
layout(location = 3) flat out vec4 extent;    // length, half width at a, at b, casing width (device px)
layout(location = 4) flat out float shaded;   // 1: a tube
layout(location = 5) flat out float dashPeriod; // B3: device px; 0: solid
layout(location = 6) flat out vec2 strokeStyle; // PF8: pattern code, dash cap
layout(location = 7) flat out vec4 patternA;    // PF9: dash and gap lengths in line widths,
layout(location = 8) flat out vec4 patternB;    // alternating; zeros after the last

layout(std140, binding = 0) uniform Draw {
    mat4 mvp;      // clip from the chunk's anchor frame
    vec4 viewport; // device width, device height, device pixel ratio, NDC y of screen up
    vec4 depth;    // relative bias, additive bias, R19 casing alpha (of the paint's), least clip w drawn
    vec4 style;    // selection pass (1), selection casing width (logical px), R19 line casing
                   // pass (1), R19 casing width (logical px)
    vec4 relief;   // slope factor, meters per device px (per meter of distance in perspective),
                   // alpha scale (the ghost pass's), orthographic depth per meter (0: perspective)
    vec4 east;     // R39's ground east (network_marker.vert); w: R33's least screen size, device
                   // px (0: everything drawn)
} draw;

out gl_PerVertex { vec4 gl_Position; };

// Corner of the quad: along (0 at a, 1 at b) and across (-1, 1).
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

// Moves a depth toward the eye: by a share of itself (perspective) or a fixed amount
// (orthographic). Reversed depth is 0..1 in NDC on every backend (CameraView::projectionMatrix
// remaps only the standard convention).
float biasedDepth(float z)
{
    return z * (1.0 + draw.depth.x) + draw.depth.y;
}

// P4.1 (P4 sub-plan R6): what lies on the terrain moves toward the eye by what its reach on the
// screen spans there, times the slope factor, so the surface under its near half does not cut it.
// Perspective: a share of the distance (reversed infinite depth is near / distance).
float surfaceDepth(float z, float reachPx)
{
    float meters = reachPx * draw.relief.y * draw.relief.x;
    if (draw.relief.w > 0.0)
        return z + meters * draw.relief.w;
    return z / (1.0 - min(meters, 0.5));
}

void fold()
{
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    local = vec2(0.0);
    paint = vec4(0.0);
    casing = vec4(0.0);
    extent = vec4(0.0);
    shaded = 0.0;
    dashPeriod = 0.0;
    strokeStyle = vec2(0.0);
    patternA = vec4(0.0);
    patternB = vec4(0.0);
}

// Device pixels a meter spans at a point of clip w (perspective: w is the distance).
float pixelsPerMeter(float w)
{
    return 1.0 / (draw.relief.y * (draw.relief.w > 0.0 ? 1.0 : max(w, 1e-6)));
}

// PF8: a Qt::PenStyle code's dash and gap lengths in line widths, alternating, zeros after the
// last: Dash {4, 2}, Dot {1, 2}, DashDot {4, 2, 1, 2}, DashDotDot {4, 2, 1, 2, 1, 2}; PF9: 6
// (custom) the piece's own list; none for any other (solid). Their sum is networksnapshot.cpp's
// strokeUnits.
void patternOf(int code, out vec4 a, out vec4 b)
{
    a = vec4(0.0);
    b = vec4(0.0);
    if (code == 2) {
        a = vec4(4.0, 2.0, 0.0, 0.0);
    } else if (code == 3) {
        a = vec4(1.0, 2.0, 0.0, 0.0);
    } else if (code == 4) {
        a = vec4(4.0, 2.0, 1.0, 2.0);
    } else if (code == 5) {
        a = vec4(4.0, 2.0, 1.0, 2.0);
        b = vec4(1.0, 2.0, 0.0, 0.0);
    } else if (code == 6) {
        a = customA;
        b = customB;
    }
}

void main()
{
    bool selectionPass = draw.style.x > 0.5;
    bool casingPass = draw.style.z > 0.5;
    vec4 c = selectionPass ? selectedColor : (resultColor.a > 0.0 ? resultColor : color);
    if ((selected > 0.5) != selectionPass || c.a <= 0.0) {
        fold();
        return;
    }

    // Keep the part in front of the near plane (perspective only: there w is the distance).
    vec4 clipA = draw.mvp * vec4(pointA, 1.0);
    vec4 clipB = draw.mvp * vec4(pointB, 1.0);
    float leastW = draw.depth.w;
    bool capA = mod(widths.z, 2.0) > 0.5;
    bool capB = widths.z > 1.5;
    if (clipA.w < leastW && clipB.w < leastW) {
        fold();
        return;
    }
    if (clipA.w < leastW) {
        clipA = mix(clipA, clipB, (leastW - clipA.w) / (clipB.w - clipA.w));
        capA = false;
    } else if (clipB.w < leastW) {
        clipB = mix(clipB, clipA, (leastW - clipB.w) / (clipA.w - clipB.w));
        capB = false;
    }
    vec3 ndcA = clipA.xyz / clipA.w;
    vec3 ndcB = clipB.xyz / clipB.w;

    // Device pixels from the screen's center, along the NDC axes.
    vec2 halfSize = 0.5 * draw.viewport.xy;
    vec2 screenA = ndcA.xy * halfSize;
    vec2 screenB = ndcB.xy * halfSize;
    vec2 axis = screenB - screenA;
    float len = length(axis);
    // R33: an unselected body or stem under a device pixel whole is not drawn.
    if (draw.east.w > 0.0 && widths.z > 3.5 && !selectionPass &&
        max(len, tube * pixelsPerMeter(min(clipA.w, clipB.w))) < draw.east.w) {
        fold();
        return;
    }
    vec2 along = len > 1e-4 ? axis / len : vec2(1.0, 0.0);
    vec2 across = vec2(-along.y, along.x);

    float dpr = draw.viewport.z;
    float width = resultWidth > 0.0 ? resultWidth : widths.x; // C3
    float inner = 0.5 * (selectionPass ? widths.y : width) * dpr;
    float innerA = inner;
    float innerB = inner;
    if (tube > 0.0) {
        innerA = max(inner, 0.5 * tube * pixelsPerMeter(clipA.w));
        innerB = max(inner, 0.5 * tube * pixelsPerMeter(clipB.w));
    }
    if (casingPass) {
        innerA += draw.style.w * dpr;
        innerB += draw.style.w * dpr;
    }
    float casingWidth = selectionPass ? draw.style.y * dpr : 0.0;

    vec2 corner = kCorner[gl_VertexIndex % 6];
    bool atB = corner.x > 0.5;
    float reach = (atB ? innerB : innerA) + casingWidth + 1.0; // one device pixel to antialias
    float u = atB ? len + (capB ? reach : 0.0) : (capA ? -reach : 0.0);
    float v = corner.y * reach;
    vec2 screen = screenA + along * u + across * v;
    float t = len > 1e-4 ? clamp(u / len, 0.0, 1.0) : 0.0;

    float z = biasedDepth(mix(ndcA.z, ndcB.z, t));
    if (widths.w > 0.5)
        z = surfaceDepth(z, reach);
    gl_Position = vec4(screen / halfSize, z, 1.0);
    local = vec2(u, v);
    paint = casingPass ? vec4(casingFor(c.rgb), draw.depth.z * c.a * draw.relief.z)
                       : vec4(c.rgb, c.a * draw.relief.z);
    casing = vec4(casingFor(selectedColor.rgb), selectedColor.a * draw.relief.z);
    extent = vec4(len, innerA, innerB, casingWidth);
    shaded = (tube > 0.0 && !casingPass) ? 1.0 : 0.0;
    // C3: a result dash replaces the piece's; a result width keeps the piece's period in widths.
    // PF8: the result's code (no pen has no period: solid; PF9: nor a custom one without a list).
    int code = int((resultDash >= 0.0 ? resultDash : stroke.x) + 0.5);
    vec4 a;
    vec4 b;
    patternOf(code, a, b);
    float units = dot(a, vec4(1.0)) + dot(b, vec4(1.0));
    float period = resultDash >= 0.0 ? units * width : dash * width / max(widths.x, 0.001);
    dashPeriod = tube > 0.0 ? 0.0 : period * dpr;
    strokeStyle = vec2(float(code), stroke.y);
    patternA = a;
    patternB = b;
}
