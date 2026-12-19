#version 440

// T3b (owner 2026-12-14): a storage unit's prism on its footprint, among the network's solids
// (R27): plain triangles from the chunk's anchor, already at their displayed heights, drawn into
// the network's color and depth layer with the solids' Solid block (group 0), so the layer puts
// them over the scene as it puts the cylinders they replace: on top, in front of the ground, or
// ghosted behind it. Selected, the selection pen's color; with a result color, that color.

layout(location = 0) in vec3 position;      // relative to the chunk anchor
layout(location = 1) in vec4 color;         // straight RGBA
layout(location = 2) in vec4 selectedColor; // straight RGBA
layout(location = 3) in float selected;     // 1 when the prism's node is selected
layout(location = 4) in vec4 resultColor;   // straight RGBA from the results; alpha 0: color

layout(location = 0) out vec3 eyePosition;
layout(location = 1) flat out vec4 paint; // straight RGBA

layout(std140, binding = 0) uniform Solid {
    mat4 viewFromAnchor; // eye space from the chunk's anchor frame
    mat4 projection;     // clip from eye space, with the backend's corrections
    vec4 viewport;
    vec4 up;
    vec4 style;          // -, -, -, orthographic (1)
    vec4 depth;
    vec4 light;          // R30: the sun in eye space (xyz), Lambert share of the shading
    vec4 exposure;       // R38: the sun's brightness on the lit solids; the group drawn, -, -
} solid;

out gl_PerVertex { vec4 gl_Position; };

void main()
{
    vec4 eye = solid.viewFromAnchor * vec4(position, 1.0);
    eyePosition = eye.xyz;
    gl_Position = solid.projection * eye;
    paint = selected > 0.5 ? selectedColor : (resultColor.a > 0.0 ? resultColor : color);
}
