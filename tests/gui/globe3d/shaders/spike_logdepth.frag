#version 440

// 3D globe viewer P0: logarithmic depth for backends whose clip depth is [-1, 1] (OpenGL).
// Window depth = log2(1 + w) / log2(1 + far). Writing depth turns off early depth testing.

layout(location = 0) in float eyeDepth;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 mvp;
    vec4 color;
    vec4 params; // x = 1 / log2(1 + far)
} ubuf;

void main()
{
    gl_FragDepth = log2(max(1.0e-6, 1.0 + eyeDepth)) * ubuf.params.x;
    fragColor = ubuf.color;
}
