#version 440

// 3D globe viewer P2, pass 10: the background behind the terrain, and the haze line over it.
// Colors and stops are the design spec section 12 and the mocks in
// workplans/artifacts/3d-globe-viewer-2026-12-05/mock/:
// - from orbit (scene_orbit.svg): space, a radial gradient #0b1a2a -> #040a12 over 0.75 of the view;
//   stars #cfe2f5 at 30-80 %; the atmosphere rim from the limb (#6cc0ff at 55 %) out to 1.105 radii
//   (#4fb2ff, clear);
// - near the ground (scene_perspective.svg): a vertical gradient from #071320 at the top of the view
//   to #3b6f9c at the horizon (#12304b at 28 % of the way up), and a 2 px haze line #8cc4f0 at 35 %
//   on the horizon.
// The two blend by the orbit look, which the renderer sets from the eye's altitude.

layout(location = 0) in vec2 ndc;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform Sky {
    vec4 originS;
    vec4 rightS;
    vec4 upS;
    vec4 forwardS;
    vec4 rightW;
    vec4 upW;
    vec4 forwardW;
    vec4 zenith;
    vec4 viewport;
    vec4 sun;
} sky;

const vec3 SPACE_0 = vec3(0x0b, 0x1a, 0x2a) / 255.0;
const vec3 SPACE_1 = vec3(0x04, 0x0a, 0x12) / 255.0;
const vec3 STAR = vec3(0xcf, 0xe2, 0xf5) / 255.0;
const vec3 RIM_0 = vec3(0x6c, 0xc0, 0xff) / 255.0;
const vec3 RIM_1 = vec3(0x4f, 0xb2, 0xff) / 255.0;
const vec3 SKY_TOP = vec3(0x07, 0x13, 0x20) / 255.0;
const vec3 SKY_MID = vec3(0x12, 0x30, 0x4b) / 255.0;
const vec3 SKY_HORIZON = vec3(0x3b, 0x6f, 0x9c) / 255.0;
const vec3 HAZE_LINE = vec3(0x8c, 0xc4, 0xf0) / 255.0;
const vec3 SUN_GLOW = vec3(1.0, 0.86, 0.62); // the sun's disc and glow (mesh_water.frag mirrors it)
const float PI = 3.14159265358979;

float hash(vec2 p)
{
    p = fract(p * vec2(443.897, 441.423));
    p += dot(p, p.yx + 19.19);
    return fract((p.x + p.y) * p.x);
}

// Stars fixed to the sky: one chance per 2 x 2 degree cell, about 0.045 stars per square degree.
float stars(vec3 dir, float radiansPerPixel, float dpr)
{
    float lon = atan(dir.y, dir.x);
    float lat = asin(clamp(dir.z, -1.0, 1.0));
    float cellSize = radians(2.0);
    vec2 cell = floor(vec2(lon, lat) / cellSize);
    float alpha = 0.0;
    for (int i = -1; i <= 1; ++i) {
        for (int j = -1; j <= 1; ++j) {
            vec2 c = cell + vec2(float(i), float(j));
            if (hash(c) > 0.18)
                continue;
            vec2 at = (c + vec2(hash(c + 17.0), hash(c + 31.0))) * cellSize;
            vec3 starDir = vec3(cos(at.y) * cos(at.x), cos(at.y) * sin(at.x), sin(at.y));
            float pixels = acos(clamp(dot(dir, starDir), -1.0, 1.0)) / radiansPerPixel;
            float radius = (0.4 + 0.7 * hash(c + 53.0)) * 1.2 * dpr;
            float opacity = 0.3 + 0.5 * hash(c + 71.0);
            alpha = max(alpha, opacity * clamp(radius + 0.5 - pixels, 0.0, 1.0));
        }
    }
    return alpha;
}

void main()
{
    bool hazePass = sky.upS.w > 0.5;
    bool flatFrame = sky.upW.w > 0.5;
    float orbit = sky.forwardS.w;

    // The sky colors read a perspective ray in every mode.
    vec3 dirW = normalize(sky.forwardW.xyz + ndc.x * sky.rightW.xyz + ndc.y * sky.upW.xyz);
    float elevation = asin(clamp(dot(dirW, sky.zenith.xyz), -1.0, 1.0)) + sky.zenith.w;

    if (hazePass) {
        float pixels = abs(elevation) / sky.viewport.z;
        float coverage = clamp(1.0 * sky.viewport.w + 0.5 - pixels, 0.0, 1.0);
        float alpha = 0.35 * coverage * (1.0 - orbit);
        if (alpha <= 0.0)
            discard;
        fragColor = vec4(HAZE_LINE * alpha, alpha);
        return;
    }

    float t = clamp(elevation / max(sky.forwardW.w, 1e-4), 0.0, 1.0);
    vec3 ground = t < 0.28 ? mix(SKY_HORIZON, SKY_MID, t / 0.28) : mix(SKY_MID, SKY_TOP, (t - 0.28) / 0.72);
    // R30's sun over the horizon (owner 2026-12-09): a disc about half a degree across and a warm
    // glow around it, so the water's reflection has a sun to mirror.
    float sunUp = sky.sun.w * smoothstep(0.0, 0.05, dot(sky.sun.xyz, sky.zenith.xyz));
    float toSun = dot(dirW, sky.sun.xyz);
    ground += SUN_GLOW * sunUp *
              (0.35 * pow(max(toSun, 0.0), 40.0) + smoothstep(0.99985, 0.99996, toSun));

    vec3 color = ground;
    if (!flatFrame && orbit > 0.0) {
        vec2 uv = ndc * 0.5;
        vec3 space = mix(SPACE_0, SPACE_1, clamp(length(uv / 0.75), 0.0, 1.0));
        space = mix(space, STAR, stars(dirW, sky.viewport.z, sky.viewport.w));

        // The rim: how close the pixel's ray passes the Earth's center, in radii.
        vec3 o = sky.originS.xyz;
        vec3 d;
        if (sky.originS.w > 0.5) {
            o += ndc.x * sky.rightS.xyz + ndc.y * sky.upS.xyz;
            d = normalize(sky.forwardS.xyz);
        } else {
            d = normalize(sky.forwardS.xyz + ndc.x * sky.rightS.xyz + ndc.y * sky.upS.xyz);
        }
        float along = -dot(o, d);
        float closest = along > 0.0 ? length(o + along * d) : length(o);
        float r = (closest - 1.0) / 0.105;
        if (r >= 0.0 && r <= 1.0) {
            float a = 0.55 * (1.0 - r);
            space = mix(space, mix(RIM_0, RIM_1, r), a);
        }
        color = mix(ground, space, orbit);
    }
    fragColor = vec4(color, 1.0);
}
