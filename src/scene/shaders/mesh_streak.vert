#version 440

// 3D globe viewer P5.8c: a 2D results layer's flow streaks (include/scene/meshoverlaypass.h). One
// instance per straight piece of a trail lying on the water (MeshStreaksSnapshot); six vertices
// make a quad around it in device pixels, as network_line.vert does, so a trail keeps its width
// at any range. Each end has its own straight RGBA (the alpha is the trail's fade there) and its
// own width; both are interpolated along the piece. Moved toward the eye by the network's
// relative depth bias (mesh_arrow.vert), so the cells under a trail on a dry bed do not cut it.

layout(location = 0) in vec3 pointA; // the end toward the tail, relative to the chunk anchor
layout(location = 1) in vec3 pointB; // the end toward the head
layout(location = 2) in vec4 colorA; // straight RGBA at a
layout(location = 3) in vec4 colorB; // straight RGBA at b
layout(location = 4) in vec2 widths; // logical px at a, at b

layout(location = 0) out vec4 paint;     // straight RGBA
layout(location = 1) out float across;   // device px from the axis
layout(location = 2) out float halfWidth; // device px

layout(std140, binding = 0) uniform Draw {
    mat4 mvp;
    vec4 viewport; // device width, device height, device pixel ratio, NDC y of screen up
    vec4 depth;    // relative bias, additive bias, -, least clip w drawn
    vec4 relief;   // unused here
} draw;

out gl_PerVertex { vec4 gl_Position; };

// Corner of the quad: along (0 at a, 1 at b) and across (-1, 1).
const vec2 kCorner[6] = vec2[6](vec2(0.0, -1.0), vec2(1.0, -1.0), vec2(1.0, 1.0),
                                vec2(0.0, -1.0), vec2(1.0, 1.0), vec2(0.0, 1.0));

void fold()
{
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    paint = vec4(0.0);
    across = 0.0;
    halfWidth = 0.0;
}

void main()
{
    if (colorA.a <= 0.0 && colorB.a <= 0.0) {
        fold();
        return;
    }
    // Keep the part in front of the near plane (perspective only: there w is the distance).
    vec4 clipA = draw.mvp * vec4(pointA, 1.0);
    vec4 clipB = draw.mvp * vec4(pointB, 1.0);
    float leastW = draw.depth.w;
    float tA = 0.0;
    float tB = 1.0;
    if (clipA.w < leastW && clipB.w < leastW) {
        fold();
        return;
    }
    if (clipA.w < leastW) {
        tA = (leastW - clipA.w) / (clipB.w - clipA.w);
        clipA = mix(clipA, clipB, tA);
    } else if (clipB.w < leastW) {
        tB = 1.0 - (leastW - clipB.w) / (clipA.w - clipB.w);
        clipB = mix(draw.mvp * vec4(pointA, 1.0), clipB, tB);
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
    vec2 side = vec2(-along.y, along.x);

    vec2 corner = kCorner[gl_VertexIndex % 6];
    float t = mix(tA, tB, corner.x);
    float inner = 0.5 * mix(widths.x, widths.y, t) * draw.viewport.z;
    float reach = inner + 1.0; // one device pixel to antialias
    vec2 screen = mix(screenA, screenB, corner.x) + side * (corner.y * reach);

    float z = mix(ndcA.z, ndcB.z, corner.x);
    // Reversed depth (nearer is greater): mesh_arrow.vert's bias, here in NDC (w = 1).
    gl_Position = vec4(screen / halfSize, z * (1.0 + draw.depth.x) + draw.depth.y, 1.0);
    paint = mix(colorA, colorB, t);
    across = corner.y * reach;
    halfWidth = inner;
}
