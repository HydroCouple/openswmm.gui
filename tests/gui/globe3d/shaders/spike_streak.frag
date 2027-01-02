#version 440

// 3D globe viewer P0: a streak fades from its tail to its head (premultiplied alpha).

layout(location = 0) in float along;
layout(location = 0) out vec4 fragColor;

void main()
{
    fragColor = vec4(vec3(0.85, 0.93, 1.0) * along, along);
}
