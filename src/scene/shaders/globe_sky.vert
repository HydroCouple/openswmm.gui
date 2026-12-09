#version 440

// 3D globe viewer P2, pass 10: one triangle that covers the screen; the fragment stage casts the
// ray of each pixel. ndc.y points up on every backend (the renderer passes the sign).

layout(location = 0) out vec2 ndc;

layout(std140, binding = 0) uniform Sky {
    vec4 originS;  // eye relative to the Earth's center in sphere units (z scaled by a / b), w = orthographic
    vec4 rightS;   // screen right in sphere units: tan(fov/2) x aspect (perspective) or half width / a (ortho)
    vec4 upS;      // screen up likewise; w = pass (0 background, 1 haze line)
    vec4 forwardS; // view direction in sphere units; w = orbit look (0 near the ground, 1 from orbit)
    vec4 rightW;   // world right x tan(fov/2) x aspect, for the sky colors in every mode; w = ndc y sign
    vec4 upW;      // world up x tan(fov/2); w = flat frame (1)
    vec4 forwardW; // world view direction; w = elevation of the screen's top edge above the horizon (rad)
    vec4 zenith;   // local up at the eye; w = dip of the horizon (rad)
    vec4 viewport; // device width, height, radians per device pixel, device pixel ratio
    vec4 sun;      // R30's sun in world space (its disc and glow); w = 1 when set
} sky;

out gl_PerVertex { vec4 gl_Position; };

void main()
{
    vec2 corner = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
    vec2 p = corner * 2.0 - 1.0;
    ndc = vec2(p.x, p.y * sky.rightW.w);
    gl_Position = vec4(p, 0.0, 1.0);
}
