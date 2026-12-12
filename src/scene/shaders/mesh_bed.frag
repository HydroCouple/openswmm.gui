#version 440

// Scalability S4 (2026-12-12): the bed's depth pass writes no color (the pipeline masks it off);
// the depth alone stands, for the depth copy the locator reads (mesh_bed.vert).

layout(location = 0) out vec4 fragColor;

void main()
{
    fragColor = vec4(0.0);
}
