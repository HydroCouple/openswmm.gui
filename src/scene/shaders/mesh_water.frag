#version 440

// 3D globe viewer P5.7c: the water's color. Where the triangle's corners all have water and the
// depth is over the minimum depth (R37: the boundary is that depth's contour, inside the cells,
// anti-aliased over a pixel by the depth's screen gradient):
// - ripples: four directional waves of deep-water dispersion and a fine value-noise chop, each
//   fading out as it shrinks under three pixels, advected along the velocity by a two-phase flow
//   map, tilt the normal (all scaled by the waves; 0 is a mirror). The wind's gusts (owner
//   2026-12-09, true-size optics): patches tens of meters wide drifting downwind, and the current
//   (faster water is rougher) scale the ripples and the roughness below;
// - the sky (globe_sky.frag's colors by the reflected ray's elevation, with the sun's glow) by
//   Schlick's Fresnel, F0 0.02; the ripples a pixel cannot resolve spread the reflection over
//   their slopes and lower the grazing Fresnel (a rough surface shades and masks itself), so far
//   water is no mirror and the gusts show on it;
// - the body: the bed shows through the transmittance T = exp(-depth / clarity); the rest scatters
//   the shallow color tending to the deep one with depth, lit by the R30 sun through the tiles'
//   hillshade normalization (level water keeps its color), its turbidity varying along the flow
//   and over the wind's patches;
// - the sun mirrored into the eye glints, whatever the hillshade: Cox and Munk's sun glitter over
//   a Gaussian distribution of slopes whose variance is the ripples' a pixel cannot resolve (a
//   mirror shows a small sun; far out, where the ripples have faded, a broad soft glitter), with a
//   soft shoulder instead of the target's clip;
// - R37: the water hides at least the minimum opacity of what is under it;
// - foam marks water within the shoreline width of the minimum depth, its grain riding the flow,
//   and white water streaks fast reaches;
// - R37: a line of the edge color, its width in device pixels, runs inside the boundary;
// and the row's opacity scales the result, premultiplied.

layout(location = 0) in vec3 eyePosition;
layout(location = 1) in vec2 planar;
layout(location = 2) in float depth;
layout(location = 3) in vec2 velocity;
layout(location = 4) in float noWater;

layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform Water {
    mat4 viewFromAnchor;
    mat4 projection;
    vec4 viewport;
    vec4 upWorld;
    vec4 eastWorld;
    vec4 northWorld;
    vec4 planarOffset;
    vec4 upEye;
    vec4 eastEye;
    vec4 northEye;
    vec4 sunEye;
    vec4 shallow;
    vec4 deep;
    vec4 waves[4];
    vec4 phases;
    vec4 flow;
    vec4 chop;
    vec4 edge;
    vec4 edgeColor;
    vec4 depth;
    vec4 exposure;
    vec4 gust;
    vec4 flowRough;
} water;

const vec3 SKY_TOP = vec3(0x07, 0x13, 0x20) / 255.0;
const vec3 SKY_MID = vec3(0x12, 0x30, 0x4b) / 255.0;
const vec3 SKY_HORIZON = vec3(0x3b, 0x6f, 0x9c) / 255.0;
const vec3 SUN = vec3(1.0, 0.96, 0.88);
const vec3 FOAM = vec3(0.93, 0.95, 0.95);
const vec3 SUN_GLOW = vec3(1.0, 0.86, 0.62); // globe_sky.frag's
const float GUST_SHADE = 0.25; // the body darker in a lull, brighter under a gust, at most this
const float PI = 3.14159265358979;

// A lattice point's value in [0, 1]; the lattice repeats every 4,096 cells (integer arithmetic, the
// same on every device; waterpass.cpp wraps the drifts at that period).
float hash(ivec2 cell)
{
    uvec2 q = uvec2(cell & ivec2(4095));
    uint h = (q.x * 73856093u) ^ (q.y * 19349663u);
    h ^= h >> 13u;
    h *= 0x5bd1e995u;
    h ^= h >> 15u;
    return float(h & 0xffffffu) / 16777215.0;
}

// Value noise with quintic smoothing: the value and its gradient (per cell).
vec3 noise(vec2 p)
{
    vec2 i = floor(p);
    vec2 f = p - i;
    vec2 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    vec2 du = 30.0 * f * f * (f * (f - 2.0) + 1.0);
    ivec2 c = ivec2(i);
    float a = hash(c);
    float b = hash(c + ivec2(1, 0));
    float e = hash(c + ivec2(0, 1));
    float g = hash(c + ivec2(1, 1));
    float k1 = b - a;
    float k2 = e - a;
    float k4 = a - b - e + g;
    return vec3(a + k1 * u.x + k2 * u.y + k4 * u.x * u.y,
                du * vec2(k1 + k4 * u.y, k2 + k4 * u.x));
}

// The ripples' slope (east, north) at planar position p, meters; each fades as it shrinks under
// three pixels of pixelMeters.
vec2 rippleSlope(vec2 p, float pixelMeters)
{
    vec2 slope = vec2(0.0);
    for (int i = 0; i < 4; ++i) {
        vec4 w = water.waves[i];
        float fade = clamp(2.0 * PI / w.z / (3.0 * pixelMeters) - 1.0, 0.0, 1.0);
        slope += fade * w.w * cos(w.z * dot(w.xy, p) - water.phases[i]) * w.xy;
    }
    float cell = water.chop.z;
    float fade = clamp(cell / (3.0 * pixelMeters) - 1.0, 0.0, 1.0);
    slope += fade * water.chop.w * noise((p - water.chop.xy) / cell).yz;
    return slope;
}

// The slope variance (both axes) of the ripples too fine for the pixel: they roughen the glint.
float unresolvedVariance(float pixelMeters)
{
    float variance = 0.0;
    for (int i = 0; i < 4; ++i) {
        vec4 w = water.waves[i];
        float fade = clamp(2.0 * PI / w.z / (3.0 * pixelMeters) - 1.0, 0.0, 1.0);
        variance += (1.0 - fade) * 0.5 * w.w * w.w;
    }
    float fade = clamp(water.chop.z / (3.0 * pixelMeters) - 1.0, 0.0, 1.0);
    return variance + (1.0 - fade) * 0.5 * water.chop.w * water.chop.w;
}

// globe_sky.frag's gradient by elevation over the horizon (radians).
vec3 skyAt(float elevation)
{
    float t = clamp(elevation / (0.5 * PI), 0.0, 1.0);
    return t < 0.28 ? mix(SKY_HORIZON, SKY_MID, t / 0.28) : mix(SKY_MID, SKY_TOP, (t - 0.28) / 0.72);
}

// The sky seen along a reflected ray by a surface of slope deviation sigma: the gradient spread
// over the slopes (three samples two sigmas apart), plus the sun's glow (globe_sky.frag's).
vec3 skySeen(vec3 reflected, vec3 up, vec3 sun, float sunUp, float sigma)
{
    float elevation = asin(clamp(dot(reflected, up), -1.0, 1.0));
    float spread = 2.0 * sigma;
    vec3 sky = 0.5 * skyAt(elevation) +
               0.25 * (skyAt(elevation + spread) + skyAt(elevation - spread));
    return sky + SUN_GLOW * sunUp * 0.35 * pow(max(dot(reflected, sun), 0.0), 40.0);
}

// Value noise's value, sampled along the flow map's two phases (still water: one place).
float flowNoise(vec2 p, vec2 velocity, float cell, float seed)
{
    return water.flow.z * noise((p - velocity * water.flow.x) / cell + seed).x +
           water.flow.w * noise((p - velocity * water.flow.y) / cell + seed).x;
}

void main()
{
    // Before any discard: the derivatives need the whole quad.
    float pixelMeters = max(max(length(dFdx(planar)), length(dFdy(planar))), 1e-4);
    float depthPerPixel = length(vec2(dFdx(depth), dFdy(depth)));
    // Device pixels from the boundary (the minimum depth's contour), positive in the water; the
    // pixel's share of water is the box filter's.
    float over = depth - water.edge.x;
    float inside = depthPerPixel > 0.0 ? over / depthPerPixel : (over > 0.0 ? 1e6 : -1e6);
    float coverage = clamp(inside + 0.5, 0.0, 1.0);
    if (noWater > 0.0 || coverage <= 0.0)
        discard;

    // The wind and the current roughen the water: gusts in drifting patches (true size, so a far
    // view sees them where it cannot see a ripple), and faster water more. Both scale the ripples
    // and the roughness the sky and the glint see; the waves at 0 keep a still mirror.
    float waves = water.planarOffset.z;
    float strength = waves;
    float speed = length(velocity);
    float gust = 1.0;
    if (waves > 0.0) {
        float contrast = water.gust.w;
        gust = (1.0 - contrast) +
               2.0 * contrast * noise((planar - water.gust.xy) / water.gust.z).x;
        strength *= gust * (1.0 + water.flowRough.x * smoothstep(0.0, water.flowRough.y, speed));
    }

    // The ripples, carried along the flow by two phases that take turns.
    vec2 slope = vec2(0.0);
    if (strength > 0.0) {
        slope = water.flow.z * rippleSlope(planar - velocity * water.flow.x, pixelMeters) +
                water.flow.w * rippleSlope(planar - velocity * water.flow.y, pixelMeters);
        slope *= strength;
    }
    vec3 up = normalize(water.upEye.xyz);
    vec3 normal =
        normalize(up - slope.x * water.eastEye.xyz - slope.y * water.northEye.xyz);
    vec3 toEye = water.viewport.w > 0.5 ? vec3(0.0, 0.0, 1.0) : normalize(-eyePosition);
    vec3 sun = water.sunEye.xyz;
    float sunUp = smoothstep(0.0, 0.05, dot(sun, up));

    // The ripples a pixel cannot resolve: a Gaussian distribution of slopes (variance at least the
    // sun's own, about 0.01^2) that spreads the sky's reflection, lowers the grazing Fresnel (a
    // rough surface shades and masks itself) and roughens the glint.
    float variance = 1e-4 + strength * strength * unresolvedVariance(pixelMeters);
    float sigma = sqrt(variance);
    float rough = smoothstep(0.0, 0.05, sigma);
    float cosine = max(dot(normal, toEye), 0.0);
    float fresnel = 0.02 + 0.98 * pow(1.0 - cosine, 5.0) * (1.0 - 0.4 * rough);
    vec3 reflected = reflect(-toEye, normal);
    vec3 sky = skySeen(reflected, up, sun, sunUp, sigma);

    // The body: what is under the water fades with depth into its own color; its turbidity
    // varies along the flow at the turbidity cell (fading as a pixel outgrows it) and over the
    // wind's patches, both only while the waves are on (a mirror stays one color).
    float transmittance = exp(-depth / max(water.upEye.w, 1e-3));
    vec3 body = mix(water.shallow.rgb, water.deep.rgb, 1.0 - transmittance);
    if (waves > 0.0) {
        float cell = water.flowRough.z;
        float fade = clamp(cell / (3.0 * pixelMeters) - 1.0, 0.0, 1.0);
        float turbidity = 2.0 * flowNoise(planar, velocity, cell, 3.0) - 1.0;
        body *= 1.0 + water.flowRough.w * fade * turbidity + GUST_SHADE * (gust - 1.0);
    }
    float s = water.sunEye.w;
    float lit = ((1.0 - s) + s * max(dot(normal, sun), 0.0)) /
                max((1.0 - s) + s * max(dot(up, sun), 0.0), 1e-3);

    // The sun mirrored into the eye: the probability of the facet that mirrors it, its Fresnel,
    // and the sun's strength, with a soft shoulder so the highlight rolls off instead of clipping.
    vec3 halfway = normalize(toEye + sun);
    float cosBeta = max(dot(normal, halfway), 1e-3);
    float cos2 = cosBeta * cosBeta;
    float facets = exp(-(1.0 - cos2) / (cos2 * variance)) / (PI * variance);
    float facetFresnel = 0.02 + 0.98 * pow(1.0 - max(dot(toEye, halfway), 0.0), 5.0);
    float glint = water.planarOffset.w * sunUp * 0.6 * facetFresnel * facets /
                  (4.0 * cos2 * cos2 * max(cosine, 0.05));
    glint = glint / (1.0 + glint);

    // R37: the body hides at least the least opacity, so shallow water reads.
    float absorbed = max(1.0 - transmittance, water.edge.z);
    vec3 color = fresnel * sky + (1.0 - fresnel) * absorbed * body * lit * water.exposure.x +
                 glint * SUN; // R38: the sun's brightness on the lit body, not its mirror image
    float alpha = 1.0 - (1.0 - fresnel) * (1.0 - absorbed);

    // Foam: along the shoreline, and as white water where the current is fast; its grain rides the
    // flow (one place on still water); an even wash where pixels outgrow the grain.
    float width = water.eastEye.w;
    if (width > 0.0) {
        float grain = 0.6 * flowNoise(planar, velocity, 0.35, 0.0) +
                      0.4 * flowNoise(planar, velocity, 0.13, 17.0);
        float coarse = clamp(pixelMeters / 0.13 - 1.0, 0.0, 1.0);
        float foam = 0.0;
        if (over < width) {
            float edge = 1.0 - over / width;
            foam = mix(smoothstep(0.9 - edge, 1.1 - edge, grain) * 0.85, edge * 0.5, coarse);
        }
        float rapids = smoothstep(water.flowRough.y, 2.0 * water.flowRough.y, speed);
        foam = max(foam, rapids * mix(smoothstep(0.55, 0.75, grain) * 0.7, 0.35, coarse));
        color = FOAM * foam + color * (1.0 - foam);
        alpha = foam + alpha * (1.0 - foam);
    }

    // R37: the boundary line, inside the water, its far side anti-aliased as the boundary is.
    float lineWidth = water.edge.y;
    if (lineWidth > 0.0) {
        float line = clamp(lineWidth - inside + 0.5, 0.0, 1.0) * water.edgeColor.a;
        color = water.edgeColor.rgb * line + color * (1.0 - line);
        alpha = line + alpha * (1.0 - line);
    }

    float opacity = water.northEye.w * coverage;
    fragColor = vec4(color * opacity, alpha * opacity);
}
