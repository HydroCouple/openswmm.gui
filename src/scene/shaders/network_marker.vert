#version 440

// 3D globe viewer P4a: node glyphs (include/scene/networkpass.h). One instance per node; six
// vertices make a square around its projected position in device pixels, large enough for the
// glyph, its outline and one pixel of antialiasing. Drawn with w = 1 at the node's own depth.
//
// Nodes not in this pass (selected or not) fold to a point off the screen.
//
// P4.7 (R19): an unselected glyph wears a casing outside its outline (its fill without one) in
// the contrast color of that paint; the square grows by it.
//
// R39: a ground glyph (a node's ring where it meets the terrain) lays its square in the ground
// plane at the node instead, east and north, sized in the device pixels a meter spans there: it
// foreshortens with the tilt and reads as lying on the ground.

layout(location = 0) in vec3 position;        // relative to the chunk anchor
layout(location = 1) in vec4 fill;            // straight RGBA
layout(location = 2) in vec4 outline;
layout(location = 3) in vec4 selectedFill;
layout(location = 4) in vec4 selectedOutline;
layout(location = 5) in vec4 params;          // diameter, outline width, selected outline width (logical px), MarkerShape
layout(location = 6) in float selected;       // 1 when the node is selected
layout(location = 7) in vec4 resultFill;      // P4.6a: straight RGBA from the results; alpha 0: fill
layout(location = 8) in vec4 resultOutline;   // with resultFill: its outline
layout(location = 9) in float ground;         // R39: 1 lies flat on the terrain
layout(location = 10) in float resultSize;    // C3: diameter, logical px, from the results; 0: params.x
layout(location = 11) in float resultShape;   // C3: MarkerShape from the results; < 0: params.w

layout(location = 0) out vec2 local;          // device px from the center, screen up +y
layout(location = 1) flat out vec4 fillColor;
layout(location = 2) flat out vec4 outlineColor;
layout(location = 3) flat out vec4 glyph;     // radius, outline width (device px), MarkerShape, casing width (device px)
layout(location = 4) flat out vec4 casingColor; // straight RGBA
layout(location = 5) flat out float lying;      // R39: 1 for a ground glyph

layout(std140, binding = 0) uniform Draw {
    mat4 mvp;
    vec4 viewport; // device width, device height, device pixel ratio, NDC y of screen up
    vec4 depth;    // relative bias, additive bias, R19 casing alpha (of the paint's), least clip w drawn
    vec4 style;    // selection pass (1), selection casing width (logical px), R19 line casing
                   // pass (1), R19 casing width (logical px)
    vec4 relief;   // slope factor, meters per device px (per meter of distance in perspective),
                   // alpha scale (the ghost pass's), orthographic depth per meter (0: perspective)
    vec4 east;     // R39: the ground plane's east, in the anchor frame
    vec4 north;    // R39: the ground plane's north
} draw;

out gl_PerVertex { vec4 gl_Position; };

// OpenSWMM::Render::selectionCasingColor: near-black or white, whichever contrasts more.
vec3 casingFor(vec3 c)
{
    vec3 linear = mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c));
    float luminance = dot(linear, vec3(0.2126, 0.7152, 0.0722));
    float againstNearBlack = (luminance + 0.05) / (0.0124 + 0.05);
    float againstWhite = 1.05 / (luminance + 0.05);
    return againstNearBlack >= againstWhite ? vec3(29.0, 29.0, 31.0) / 255.0 : vec3(1.0);
}

const vec2 kCorner[6] = vec2[6](vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(1.0, 1.0),
                                vec2(-1.0, -1.0), vec2(1.0, 1.0), vec2(-1.0, 1.0));

float biasedDepth(float z) // as in network_line.vert
{
    return z * (1.0 + draw.depth.x) + draw.depth.y;
}

// As in network_line.vert. P4.1 (P4 sub-plan R6): what lies on the terrain moves toward the eye by what its reach on the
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
    fillColor = vec4(0.0);
    outlineColor = vec4(0.0);
    glyph = vec4(0.0);
    casingColor = vec4(0.0);
    lying = 0.0;
}

void main()
{
    bool selectionPass = draw.style.x > 0.5;
    vec4 clip = draw.mvp * vec4(position, 1.0);
    if ((selected > 0.5) != selectionPass || clip.w < draw.depth.w) {
        fold();
        return;
    }
    vec3 ndc = clip.xyz / clip.w;
    float dpr = draw.viewport.z;
    float radius = 0.5 * (resultSize > 0.0 ? resultSize : params.x) * dpr; // C3
    float outlineWidth = (selectionPass ? params.z : params.y) * dpr;
    float casingWidth = selectionPass ? 0.0 : draw.style.w * dpr;
    // The up triangle reaches 2 / sqrt(3) of the radius above the center.
    float reach = 1.1547005 * radius + 0.5 * outlineWidth + casingWidth + 1.0;
    vec2 offset = kCorner[gl_VertexIndex % 6] * reach;
    if (ground > 0.5) {
        // R39: lying on the ground; clip w kept, so the glyph's coordinates are perspective-correct.
        float metersPerPx = draw.relief.y * (draw.relief.w > 0.0 ? 1.0 : clip.w);
        vec3 lying = position + (draw.east.xyz * offset.x + draw.north.xyz * offset.y) * metersPerPx;
        vec4 corner = draw.mvp * vec4(lying, 1.0);
        vec3 cornerNdc = corner.xyz / corner.w;
        gl_Position = vec4(cornerNdc.xy, surfaceDepth(biasedDepth(cornerNdc.z), reach), 1.0) *
                      corner.w;
    } else {
        vec2 halfSize = 0.5 * draw.viewport.xy;
        gl_Position = vec4(ndc.xy + vec2(offset.x, offset.y * draw.viewport.w) / halfSize,
                           surfaceDepth(biasedDepth(ndc.z), reach), 1.0);
    }
    local = offset;
    bool recolored = resultFill.a > 0.0;
    fillColor = selectionPass ? selectedFill : (recolored ? resultFill : fill);
    outlineColor = selectionPass ? selectedOutline : (recolored ? resultOutline : outline);
    fillColor.a *= draw.relief.z;
    outlineColor.a *= draw.relief.z;
    vec4 outer = (outlineWidth > 0.0 && outlineColor.a > 0.0) ? outlineColor : fillColor;
    casingColor = vec4(casingFor(outer.rgb), draw.depth.z * outer.a);
    glyph = vec4(radius, outlineWidth, resultShape >= 0.0 ? resultShape : params.w, casingWidth);
    lying = ground;
}
