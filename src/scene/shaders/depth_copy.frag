#version 440

// Owner 2026-12-10 (M5, the ground decal): the terrain's depth (the frame's depth texture after
// the tiles), written texel by texel into the decal target's own depth, so the decal passes may
// sample the terrain's (no render pass reads its own depth attachment) and everything drawn after
// them is depth-tested against the terrain as before. The pipeline writes no color.

layout(binding = 0) uniform sampler2D terrainDepth;

layout(location = 0) out vec4 fragColor;

void main()
{
    gl_FragDepth = texelFetch(terrainDepth, ivec2(gl_FragCoord.xy), 0).r;
    fragColor = vec4(0.0);
}
