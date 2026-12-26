#version 440

// 3D globe viewer P0: the class ramp from a lookup texture; dry cells are not drawn.

layout(location = 0) in float ramp;
layout(location = 1) in float wet;
layout(location = 0) out vec4 fragColor;

layout(binding = 4) uniform sampler2D lookup;

void main()
{
    if (wet < 0.5)
        discard;
    fragColor = texture(lookup, vec2(ramp, 0.5));
}
