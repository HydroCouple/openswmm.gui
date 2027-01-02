#version 440

// 3D globe viewer (owner 2026-12-09): the water in a pipe, as the 1D Profile Plot fills it. One
// instance per piece of a conduit's tube: its axis ends, the fill's radius (a little inside the
// pipe's, so a rim shows at the water line) and the water's level over the axis at each end, in
// true meters. Six vertices make a quad in device pixels around the piece's projection;
// network_fill.frag intersects the eye ray with the capsule cut by the water's surface. The same
// squashed space as network_solid.vert: the levels are true meters there. PF9: the hatch's color
// and Qt's 8x8 pattern go on to the fragment shader. N1: a box's, trough's or elliptic tube's
// section (a little inside the link's) goes on too; the quad spans its half diagonal.

layout(location = 0) in vec3 pointA; // start, relative to the chunk anchor
layout(location = 1) in vec3 pointB; // end
layout(location = 2) in vec3 fill;   // radius (m), level over the axis at a, at b (m)
layout(location = 3) in vec4 color;  // straight RGBA
layout(location = 4) in vec4 hatchColor; // PF9: straight RGBA of the hatch's lines
layout(location = 5) in uvec2 hatch;     // PF9: Qt's 8x8 pattern, rows 0-3 then 4-7; 0: solid
layout(location = 6) in vec3 section;    // N1: kind (0 round, 1 box, 2 trough, 3 elliptic),
                                         // width, floor (m)

layout(location = 0) out vec2 ndc;          // the fragment's normalized device position
layout(location = 1) flat out vec3 solidA;  // start, squashed view space
layout(location = 2) flat out vec3 solidB;  // end
layout(location = 3) flat out vec4 paint;   // straight RGBA
layout(location = 4) flat out vec3 levels;  // radius, level at a, level at b (m)
layout(location = 5) flat out vec4 hatchPaint; // PF9: straight RGBA
layout(location = 6) flat out uvec2 hatchBits; // PF9
layout(location = 7) flat out vec3 shape;      // N1: kind, width, floor (m)

layout(std140, binding = 0) uniform Solid {
    mat4 viewFromAnchor; // eye space from the chunk's anchor frame
    mat4 projection;     // clip from eye space, with the backend's corrections
    vec4 viewport;       // device width, device height, device pixel ratio, meters per device
                         // px (per meter of distance in perspective)
    vec4 up;             // the zenith in eye space; 1 - 1 / exaggeration
    vec4 style;          // -, -, -, orthographic (1)
    vec4 depth;          // window depth = x * ndc depth + y; least clip w drawn; unused
    vec4 light;          // the sun in eye space (xyz), Lambert share of the shading
    vec4 exposure;       // the sun's brightness on the lit solids, -, PF9: the framebuffer's y
                         // up (1), -
} solid;

out gl_PerVertex { vec4 gl_Position; };

const vec2 kCorner[6] = vec2[6](vec2(0.0, -1.0), vec2(1.0, -1.0), vec2(1.0, 1.0),
                                vec2(0.0, -1.0), vec2(1.0, 1.0), vec2(0.0, 1.0));

vec3 squash(vec3 p)
{
    return p - solid.up.w * dot(p, solid.up.xyz) * solid.up.xyz;
}

void fold()
{
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    ndc = vec2(0.0);
    solidA = vec3(0.0);
    solidB = vec3(0.0);
    paint = vec4(0.0);
    levels = vec3(0.0);
    hatchPaint = vec4(0.0);
    hatchBits = uvec2(0u);
    shape = vec3(0.0);
}

// Device pixels a meter spans at a point of clip w (perspective: w is the distance).
float pixelsPerMeter(float w)
{
    return 1.0 / (solid.viewport.w * (solid.style.w > 0.5 ? 1.0 : max(w, 1e-6)));
}

void main()
{
    float radius = fill.x;
    if (color.a <= 0.0 || radius <= 0.0) {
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
    vec2 along = len > 1e-4 ? axis / len : vec2(1.0, 0.0);
    vec2 across = vec2(-along.y, along.x);

    // What the solid can span on the screen, as network_solid.vert's bound.
    float extent = section.x > 0.5 ? length(vec2(0.5 * section.y, radius)) : radius;
    float bound = 1.3 * extent * max(1.0, 1.0 / (1.0 - min(solid.up.w, 0.95)));
    vec2 corner = kCorner[gl_VertexIndex % 6];
    bool atB = corner.x > 0.5;
    float reach = bound * pixelsPerMeter(atB ? clipB.w : clipA.w) + 1.5;
    float u = atB ? len + reach : -reach;
    float v = corner.y * reach;
    vec2 screen = screenA + along * u + across * v;

    gl_Position = vec4(screen / halfSize, 0.5, 1.0); // the fragment writes the depth
    ndc = screen / halfSize;
    solidA = squash(viewA);
    solidB = squash(viewB);
    paint = color;
    levels = fill;
    hatchPaint = hatchColor;
    hatchBits = hatch;
    shape = section;
}
