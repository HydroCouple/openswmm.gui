#version 440

// Owner 2026-12-10 (M5, the ground decal): one triangle over the whole target (globe_sky.vert's),
// for depth_copy.frag.

out gl_PerVertex { vec4 gl_Position; };

void main()
{
    vec2 corner = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
    gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);
}
