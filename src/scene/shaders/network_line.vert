#version 440

// 3D globe viewer P4a: links and subcatchment outlines (include/scene/networkpass.h). One instance
// per straight piece; six vertices make a quad around it in device pixels, so a line keeps its
// width at any range. The quad is built after the projection and drawn with w = 1: the varyings
// are then linear on the screen, and so is the depth, which along a projected line is.
//
// Pieces whose feature is not in this pass (selected or not) fold to a point off the screen.

layout(location = 0) in vec3 pointA;        // start, relative to the chunk anchor
layout(location = 1) in vec3 pointB;        // end
layout(location = 2) in vec4 color;         // straight RGBA
layout(location = 3) in vec4 selectedColor; // straight RGBA
layout(location = 4) in vec4 widths;        // width, selected width (logical px), caps (1 at a, 2 at b), unused
layout(location = 5) in float selected;     // 1 when the piece's feature is selected

layout(location = 0) out vec2 local;          // device px: along from a, across from the axis
layout(location = 1) flat out vec4 paint;     // straight RGBA
layout(location = 2) flat out vec4 casing;    // straight RGBA, under the selection
layout(location = 3) flat out vec4 extent;    // length, half width, half width with the casing (device px), unused

layout(std140, binding = 0) uniform Draw {
    mat4 mvp;      // clip from the chunk's anchor frame
    vec4 viewport; // device width, device height, device pixel ratio, NDC y of screen up
    vec4 depth;    // relative bias, additive bias, unused, least clip w drawn
    vec4 style;    // selection pass (1), selection casing width (logical px), unused, unused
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

void fold()
{
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    local = vec2(0.0);
    paint = vec4(0.0);
    casing = vec4(0.0);
    extent = vec4(0.0);
}

void main()
{
    bool selectionPass = draw.style.x > 0.5;
    vec4 c = selectionPass ? selectedColor : color;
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
    vec2 along = len > 1e-4 ? axis / len : vec2(1.0, 0.0);
    vec2 across = vec2(-along.y, along.x);

    float dpr = draw.viewport.z;
    float inner = 0.5 * (selectionPass ? widths.y : widths.x) * dpr;
    float outer = inner + (selectionPass ? draw.style.y * dpr : 0.0);
    float reach = outer + 1.0; // one device pixel for the antialiased edge

    vec2 corner = kCorner[gl_VertexIndex % 6];
    float u = corner.x > 0.5 ? len + (capB ? reach : 0.0) : (capA ? -reach : 0.0);
    float v = corner.y * reach;
    vec2 screen = screenA + along * u + across * v;
    float t = len > 1e-4 ? clamp(u / len, 0.0, 1.0) : 0.0;

    gl_Position = vec4(screen / halfSize, biasedDepth(mix(ndcA.z, ndcB.z, t)), 1.0);
    local = vec2(u, v);
    paint = c;
    casing = vec4(casingFor(selectedColor.rgb), selectedColor.a);
    extent = vec4(len, inner, outer, 0.0);
}
