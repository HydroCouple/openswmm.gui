#version 440

// 3D globe viewer P5.8b: a 2D results layer's velocity arrows (include/scene/meshoverlaypass.h):
// triangles lying on the water at their cells' levels (MeshArrowsSnapshot), relative to the
// chunk's anchor, each corner with the arrow's straight RGBA. Moved toward the eye by the
// network's relative depth bias (mesh_vertex.vert's Draw block), so the cells under an arrow on
// a dry bed do not cut it.

layout(location = 0) in vec3 position; // relative to the chunk anchor
layout(location = 1) in vec4 color;    // straight RGBA

layout(location = 0) out vec4 paint;

layout(std140, binding = 0) uniform Draw {
    mat4 mvp;
    vec4 viewport; // device width, device height, device pixel ratio, NDC y of screen up
    vec4 depth;    // relative bias, additive bias, -, least clip w drawn
    vec4 relief;   // unused here
} draw;

out gl_PerVertex { vec4 gl_Position; };

void main()
{
    vec4 clip = draw.mvp * vec4(position, 1.0);
    // Reversed depth (nearer is greater): mesh_vertex.vert's biasedDepth, in clip space.
    clip.z = clip.z * (1.0 + draw.depth.x) + draw.depth.y * clip.w;
    gl_Position = clip;
    paint = color;
}
