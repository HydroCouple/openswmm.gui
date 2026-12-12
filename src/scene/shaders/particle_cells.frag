#version 440

// Particle Tracer (3D): a concentration cell's color (particle_cells.vert), premultiplied for the
// pass's premultiplied-over blend.

layout(location = 0) in vec4 paint; // straight RGBA

layout(location = 0) out vec4 fragColor;

void main()
{
    if (paint.a <= 0.0)
        discard;
    fragColor = vec4(paint.rgb * paint.a, paint.a);
}
