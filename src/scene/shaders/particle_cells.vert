#version 440

// Particle Tracer (3D): a trace's concentration, each cell's display triangles in the color of
// its class (ParticlesSnapshot's cells, their corners placed as the particles are: on the water
// at its level, else on the mesh as drawn). Moved toward the eye by the network's relative depth
// bias (mesh_streak.vert's), so the water they lie on never cuts them.

layout(location = 0) in vec3 position; // relative to the chunk anchor
layout(location = 1) in vec4 color;    // straight RGBA

layout(location = 0) out vec4 paint; // straight RGBA

layout(std140, binding = 0) uniform Draw {
    mat4 mvp;
    vec4 viewport; // unused here
    vec4 depth;    // relative bias, additive bias, -, -
    vec4 relief;   // unused here
} draw;

out gl_PerVertex { vec4 gl_Position; };

void main()
{
    vec4 clip = draw.mvp * vec4(position, 1.0);
    // Reversed depth (nearer is greater): mesh_streak.vert's bias, here in clip space.
    clip.z = clip.z * (1.0 + draw.depth.x) + draw.depth.y * clip.w;
    gl_Position = clip;
    paint = color;
}
