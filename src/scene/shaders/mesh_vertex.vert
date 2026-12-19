#version 440

// 3D globe viewer P5.8a: a 2D mesh's vertex markers (include/scene/meshoverlaypass.h). One
// instance per vertex (NetworkMarker's layout: position, fill, outline, then diameter, outline
// width, -, MarkerShape); six vertices make a square around its projected position in device
// pixels, large enough for the glyph, its outline and one pixel of antialiasing, drawn at the
// vertex's own depth moved toward the eye as network_marker.vert moves a node glyph, so the cells
// under its near half do not cut it. network_marker.frag shades it (no casing here).

layout(location = 0) in vec3 position; // relative to the chunk anchor
layout(location = 1) in vec4 fill;     // straight RGBA
layout(location = 2) in vec4 outline;
layout(location = 3) in vec4 params;   // diameter, outline width (logical px), -, MarkerShape

layout(location = 0) out vec2 local;          // device px from the center, screen up +y
layout(location = 1) flat out vec4 fillColor;
layout(location = 2) flat out vec4 outlineColor;
layout(location = 3) flat out vec4 glyph;     // radius, outline width (device px), MarkerShape, 0
layout(location = 4) flat out vec4 casingColor;
layout(location = 5) flat out float lying;    // network_marker.frag's (R39): 0, facing the screen

layout(std140, binding = 0) uniform Draw {
    mat4 mvp;
    vec4 viewport; // device width, device height, device pixel ratio, NDC y of screen up
    vec4 depth;    // relative bias, additive bias, -, least clip w drawn
    vec4 relief;   // slope factor, meters per device px (per meter of distance in perspective), -,
                   // orthographic depth per meter (0: perspective)
} draw;

out gl_PerVertex { vec4 gl_Position; };

const vec2 kCorner[6] = vec2[6](vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(1.0, 1.0),
                                vec2(-1.0, -1.0), vec2(1.0, 1.0), vec2(-1.0, 1.0));

float biasedDepth(float z) // as in network_marker.vert
{
    return z * (1.0 + draw.depth.x) + draw.depth.y;
}

float surfaceDepth(float z, float reachPx) // as in network_marker.vert
{
    float meters = reachPx * draw.relief.y * draw.relief.x;
    if (draw.relief.w > 0.0)
        return z + meters * draw.relief.w;
    return z / (1.0 - min(meters, 0.5));
}

void main()
{
    vec4 clip = draw.mvp * vec4(position, 1.0);
    if (clip.w < draw.depth.w || fill.a + outline.a <= 0.0) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        local = vec2(0.0);
        fillColor = vec4(0.0);
        outlineColor = vec4(0.0);
        glyph = vec4(0.0);
        casingColor = vec4(0.0);
        lying = 0.0;
        return;
    }
    vec3 ndc = clip.xyz / clip.w;
    float dpr = draw.viewport.z;
    float radius = 0.5 * params.x * dpr;
    float outlineWidth = params.y * dpr;
    // The up triangle reaches 2 / sqrt(3) of the radius above the center.
    float reach = 1.1547005 * radius + 0.5 * outlineWidth + 1.0;
    vec2 offset = kCorner[gl_VertexIndex % 6] * reach;
    vec2 halfSize = 0.5 * draw.viewport.xy;
    gl_Position = vec4(ndc.xy + vec2(offset.x, offset.y * draw.viewport.w) / halfSize,
                       surfaceDepth(biasedDepth(ndc.z), reach), 1.0);
    local = offset;
    fillColor = fill;
    outlineColor = outline;
    glyph = vec4(radius, outlineWidth, params.w, 0.0);
    casingColor = vec4(0.0);
    lying = 0.0;
}
