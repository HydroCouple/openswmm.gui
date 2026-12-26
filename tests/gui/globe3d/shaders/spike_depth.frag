#version 440

layout(location = 0) in float eyeDepth;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 mvp;
    vec4 color;
    vec4 params;
} ubuf;

void main()
{
    fragColor = ubuf.color;
}
