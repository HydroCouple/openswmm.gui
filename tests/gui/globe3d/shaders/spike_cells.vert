#version 440

// 3D globe viewer P0: mesh cells as plan section 4.6 lays them out. A vertex is its position
// relative to the chunk's anchor and its cell's index; the cell's value is read from the
// previous and next steps' textures (2048 wide) and blended in this stage.

layout(location = 0) in vec3 position;
layout(location = 1) in uint cell;

layout(std140, binding = 0) uniform chunk {
    mat4 mvp; // composed in double for this chunk's anchor
} c;

layout(std140, binding = 1) uniform frame {
    vec4 params; // x = blend between steps, y = ramp minimum, z = 1 / ramp span, w = wet threshold
} f;

layout(binding = 2) uniform sampler2D previousStep;
layout(binding = 3) uniform sampler2D nextStep;

layout(location = 0) out float ramp;
layout(location = 1) out float wet;

out gl_PerVertex { vec4 gl_Position; };

void main()
{
    ivec2 texel = ivec2(int(cell % 2048u), int(cell / 2048u));
    float value = mix(texelFetch(previousStep, texel, 0).r, texelFetch(nextStep, texel, 0).r, f.params.x);
    ramp = clamp((value - f.params.y) * f.params.z, 0.0, 1.0);
    wet = value > f.params.w ? 1.0 : 0.0;
    gl_Position = c.mvp * vec4(position, 1.0);
}
