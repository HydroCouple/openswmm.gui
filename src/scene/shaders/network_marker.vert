#version 440

// 3D globe viewer P4a: node glyphs (include/scene/networkpass.h). One instance per node; six
// vertices make a square around its projected position in device pixels, large enough for the
// glyph, its outline and one pixel of antialiasing. Drawn with w = 1 at the node's own depth.
//
// Nodes not in this pass (selected or not) fold to a point off the screen.

layout(location = 0) in vec3 position;        // relative to the chunk anchor
layout(location = 1) in vec4 fill;            // straight RGBA
layout(location = 2) in vec4 outline;
layout(location = 3) in vec4 selectedFill;
layout(location = 4) in vec4 selectedOutline;
layout(location = 5) in vec4 params;          // diameter, outline width, selected outline width (logical px), MarkerShape
layout(location = 6) in float selected;       // 1 when the node is selected

layout(location = 0) out vec2 local;          // device px from the center, screen up +y
layout(location = 1) flat out vec4 fillColor;
layout(location = 2) flat out vec4 outlineColor;
layout(location = 3) flat out vec4 glyph;     // radius, outline width (device px), MarkerShape, unused

layout(std140, binding = 0) uniform Draw {
    mat4 mvp;
    vec4 viewport; // device width, device height, device pixel ratio, NDC y of screen up
    vec4 depth;    // relative bias, additive bias, unused, least clip w drawn
    vec4 style;    // selection pass (1), selection casing width (logical px), unused, unused
} draw;

out gl_PerVertex { vec4 gl_Position; };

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
    fillColor = vec4(0.0);
    outlineColor = vec4(0.0);
    glyph = vec4(0.0);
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
    float radius = 0.5 * params.x * dpr;
    float outlineWidth = (selectionPass ? params.z : params.y) * dpr;
    // The up triangle reaches 2 / sqrt(3) of the radius above the center.
    float reach = 1.1547005 * radius + 0.5 * outlineWidth + 1.0;
    vec2 offset = kCorner[gl_VertexIndex % 6] * reach;
    vec2 halfSize = 0.5 * draw.viewport.xy;
    gl_Position = vec4(ndc.xy + vec2(offset.x, offset.y * draw.viewport.w) / halfSize,
                       biasedDepth(ndc.z), 1.0);
    local = offset;
    fillColor = selectionPass ? selectedFill : fill;
    outlineColor = selectionPass ? selectedOutline : outline;
    glyph = vec4(radius, outlineWidth, params.w, 0.0);
}
