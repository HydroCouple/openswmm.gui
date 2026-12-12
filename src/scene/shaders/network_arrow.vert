#version 440

// 3D globe viewer P4.6c (P4 sub-plan R13): a link's flow-direction arrowhead
// (include/scene/networkpass.h). One instance per link; six vertices make a quad around the head in
// device pixels, aligned with where the link heads on the screen (from its half-length point toward
// a point downstream), as SWMMLayerQSGRenderer's appendFlowArrowColored draws it. Drawn with w = 1
// at the link's depth, with its bias. R33: none while the link is shorter on the screen than the
// head (the link's screen length: the two points' times span).

layout(location = 0) in vec3 position; // the half-length point, relative to the chunk anchor
layout(location = 1) in vec3 toward;   // a point downstream along the link there
layout(location = 2) in vec4 color;    // straight RGBA
layout(location = 3) in vec2 size;     // length along the link, width across its base (logical px)
layout(location = 4) in float span;    // R33: the link's length over the two points'; 0: drawn

layout(location = 0) out vec2 local;       // device px: along (tip +x), across
layout(location = 1) flat out vec4 paint;  // straight RGBA
layout(location = 2) flat out vec2 extent; // half length, half width (device px)
layout(location = 3) flat out vec4 casing;       // P4.7 (R19): straight RGBA
layout(location = 4) flat out float casingWidth; // device px

layout(std140, binding = 0) uniform Draw {
    mat4 mvp;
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

void fold()
{
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    local = vec2(0.0);
    paint = vec4(0.0);
    extent = vec2(0.0);
    casing = vec4(0.0);
    casingWidth = 0.0;
}

void main()
{
    vec4 clip = draw.mvp * vec4(position, 1.0);
    vec4 ahead = draw.mvp * vec4(toward, 1.0);
    if (draw.style.x > 0.5 || color.a <= 0.0 || clip.w < draw.depth.w || ahead.w < draw.depth.w) {
        fold();
        return;
    }
    // Device pixels from the screen's center, along the NDC axes (network_line.vert's frame).
    vec2 halfSize = 0.5 * draw.viewport.xy;
    vec2 screen = clip.xy / clip.w * halfSize;
    vec2 axis = ahead.xy / ahead.w * halfSize - screen;
    float len = length(axis);
    if (len < 1e-3) { // Seen end on: no direction to show.
        fold();
        return;
    }
    float dpr = draw.viewport.z;
    if (draw.east.w > 0.0 && span > 0.0 && len * span < size.x * dpr) { // R33
        fold();
        return;
    }
    vec2 along = axis / len;
    vec2 across = vec2(-along.y, along.x);
    vec2 halfExtent = 0.5 * size * dpr;
    float casingPx = draw.style.w * dpr;
    // R19's casing, then one device pixel to antialias.
    vec2 corner = kCorner[gl_VertexIndex % 6] * (halfExtent + casingPx + 1.0);
    vec2 at = screen + along * corner.x + across * corner.y;
    gl_Position = vec4(at / halfSize, biasedDepth(clip.z / clip.w), 1.0);
    local = corner;
    paint = vec4(color.rgb, color.a * draw.relief.z);
    extent = halfExtent;
    casing = vec4(casingFor(color.rgb), draw.depth.z * paint.a);
    casingWidth = casingPx;
}
