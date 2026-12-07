#version 440

// 3D globe viewer P0 (ported from HydroCoupleComposer spike_depth.vert): a position and a
// flat color, nothing else, so a depth result is the depth buffer's and not the lighting's.
// The eye depth goes out for the logarithmic fragment stage.

layout(location = 0) in vec3 position;
layout(location = 0) out float eyeDepth;

layout(std140, binding = 0) uniform buf {
    mat4 mvp;
    vec4 color;
    vec4 params; // x = 1 / log2(1 + far) for logarithmic depth
} ubuf;

out gl_PerVertex { vec4 gl_Position; };

void main()
{
    gl_Position = ubuf.mvp * vec4(position, 1.0);
    eyeDepth = gl_Position.w;
}
