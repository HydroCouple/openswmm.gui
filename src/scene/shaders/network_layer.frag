#version 440

// 3D globe viewer P4.8 (R27): the network's layer (its nearest solid per pixel, premultiplied,
// and that solid's depth) over the scene. The pipeline's depth test against the tiles picks the
// part: in front of the surface whole, behind it ghosted, or everything (see-through); nothing
// is written to the depth. A casing pixel carries no depth of its own (network_solid.frag): it
// takes the nearest of the solids within the casing's reach.

layout(location = 0) out vec4 fragColor;

layout(binding = 1) uniform sampler2D layerColor;
layout(binding = 2) uniform sampler2D layerDepth;

layout(std140, binding = 0) uniform Layer {
    vec4 params; // alpha, the casing's reach in device px, unused
} layer;

void main()
{
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    vec4 color = texelFetch(layerColor, pixel, 0);
    if (color.a <= 0.0)
        discard;
    float depth = texelFetch(layerDepth, pixel, 0).r;
    if (depth < 1.5e-30) {
        ivec2 last = textureSize(layerDepth, 0) - ivec2(1);
        int reach = int(layer.params.y);
        for (int dy = -4; dy <= 4; ++dy)
            for (int dx = -4; dx <= 4; ++dx)
                if (abs(dx) <= reach && abs(dy) <= reach)
                    depth = max(depth,
                                texelFetch(layerDepth, clamp(pixel + ivec2(dx, dy), ivec2(0), last), 0).r);
    }
    gl_FragDepth = depth;
    fragColor = color * layer.params.x;
}
