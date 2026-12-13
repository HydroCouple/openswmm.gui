#version 440

// 3D globe viewer R40: an upside-down cone on a surcharged node (include/scene/surchargepass.h;
// owner 2026-12-09: "upside down with base pointing upward"). One instance per cone
// (SurchargeCone: position, color, up), the unit cone's vertices per vertex (the apex at height 0,
// on the node; the base, radius 1, at height 1). The axis is the node's local up; the base and the height
// are logical pixels at the base's depth, so the cone keeps its size on the screen. Its depth is
// moved toward the eye as network_marker.vert moves a node glyph, so the terrain around the base
// does not cut it. surcharge_cone.frag lights it.

layout(location = 0) in vec3 unit;   // radial x, y (radius 1), height 0 (the apex) to 1
layout(location = 1) in vec3 facet;  // the side's radial direction and 0; the base (0, 0, 1)
layout(location = 2) in vec3 position; // the apex (on the node), relative to the chunk anchor
layout(location = 3) in vec4 color;    // straight RGBA
layout(location = 4) in vec3 up;       // the axis, world

layout(location = 0) flat out vec4 paint; // straight RGBA
layout(location = 1) out vec3 normal;     // world

layout(std140, binding = 0) uniform Cone {
    mat4 mvp;      // clip from the chunk's anchor
    vec4 viewport; // device width, device height, device pixel ratio, -
    vec4 depth;    // relative bias, additive bias, -, least clip w drawn
    vec4 relief;   // slope factor, world units per device px (per unit of distance in
                   // perspective), -, orthographic depth per unit (0: perspective)
    vec4 size;     // base diameter, height (logical px), -, -
    vec4 sun;      // toward the sun, world (xyz); the Lambert share of the shading
    vec4 eye;      // toward the eye, world (xyz); R38's brightness
} cone;

out gl_PerVertex { vec4 gl_Position; };

float biasedDepth(float z) // as in network_marker.vert
{
    return z * (1.0 + cone.depth.x) + cone.depth.y;
}

float surfaceDepth(float z, float reachPx) // as in network_marker.vert
{
    float meters = reachPx * cone.relief.y * cone.relief.x;
    if (cone.relief.w > 0.0)
        return z + meters * cone.relief.w;
    return z / (1.0 - min(meters, 0.5));
}

void main()
{
    vec4 base = cone.mvp * vec4(position, 1.0);
    if (base.w < cone.depth.w || color.a <= 0.0) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        paint = vec4(0.0);
        normal = vec3(0.0, 0.0, 1.0);
        return;
    }
    float dpr = cone.viewport.z;
    float perPx = cone.relief.y * (cone.relief.w > 0.0 ? 1.0 : base.w);
    float radiusPx = 0.5 * cone.size.x * dpr;
    float heightPx = cone.size.y * dpr;
    vec3 axis = normalize(up);
    vec3 east = cross(vec3(0.0, 0.0, 1.0), axis);
    east = length(east) > 1e-6 ? normalize(east) : vec3(1.0, 0.0, 0.0);
    vec3 north = cross(axis, east);
    vec3 world = position + (east * unit.x + north * unit.y) * (radiusPx * perPx) +
                 axis * (unit.z * heightPx * perPx);
    vec4 clip = cone.mvp * vec4(world, 1.0);
    vec3 ndc = clip.xyz / clip.w;
    gl_Position = vec4(ndc.xy, surfaceDepth(biasedDepth(ndc.z), radiusPx), 1.0) * clip.w;
    // The base faces up. A side's normal leans down by the slope: (height, -radius) across the
    // radial and the axis.
    normal = facet.z > 0.5 ? axis
                           : normalize((east * facet.x + north * facet.y) * heightPx -
                                       axis * radiusPx);
    paint = color;
}
