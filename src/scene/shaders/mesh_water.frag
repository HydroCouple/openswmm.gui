#version 440

// 3D globe viewer P5.7c: the water's color. Where the triangle's corners all have water and the
// depth is over the minimum depth (R37: the boundary is that depth's contour, inside the cells,
// anti-aliased over a pixel by the depth's screen gradient):
// - ripples: four directional waves of deep-water dispersion and a fine value-noise chop, each
//   fading out as it shrinks under three pixels, advected along the velocity by a two-phase flow
//   map, tilt the normal (all scaled by the waves; 0 is a mirror). Owner 2026-12-25 (a more
//   realistic look): the waves wander: a field of smooth noise, carried by the flow, shifts each
//   wave along its heading and gathers the waves into groups, and the chop, its crests across the
//   wind, breaks the short waves' crests, so they never cross as a weave. The
//   wind's gusts (owner 2026-12-09, true-size optics): patches tens of meters wide drifting
//   downwind, and the current (faster water is rougher) scale the ripples and the roughness below;
// - the sky by Schlick's Fresnel, F0 0.02: by day a daylight sky, pale at the horizon and blue
//   overhead (owner 2026-12-25: far water is paler than near water), with the sun down the
//   backdrop's (globe_sky.frag's colors), by the reflected ray's elevation, with the sun's glow;
//   the ripples a pixel cannot resolve spread the reflection over their slopes and lower the
//   grazing Fresnel (a rough surface shades and masks itself), so far water is no mirror and the
//   gusts show on it. Far water by day (owner 2026-12-25: "further away it doesn't look like
//   water") takes more of the sky at a middling tilt, in the streaks the wind draws: true-size
//   patches and streaks 45, 14 and 5 m across, slicks paler and ruffled water darker. Up close
//   (owner 2026-12-25: "missing the reflective look real water demonstrates") the ripples bend a
//   sky worth mirroring: white clouds on a deep blue, at daylight's strength against the body,
//   with a soft shoulder. Straight down, where water mirrors next to nothing, the map keeps its
//   colors;
// - the body: the bed shows through the transmittance T = exp(-depth / clarity); the rest scatters
//   the shallow color tending to the deep one with depth, lit by the R30 sun through the tiles'
//   hillshade normalization (level water keeps its color), its turbidity varying along the flow
//   and, where a pixel cannot resolve the ripples that show them, over the wind's streaks; such
//   far water hides more of its bed (the light's slanted way down and up). The
//   ripples' relief (owner 2026-12-25): a facet turned to the sun is lighter, one turned away
//   darker, whatever the hillshade, so the ripples read all over the surface;
// - the sun mirrored into the eye glints, whatever the hillshade: Cox and Munk's sun glitter over
//   a Gaussian distribution of slopes whose variance is the ripples' a pixel cannot resolve and
//   the capillary waves' none does (a mirror shows a small sun, rippled water graded flecks; far
//   out, where the ripples have faded, a broad glitter that twinkles: its facets flash one at a
//   time), with a soft shoulder instead of the target's clip;
// - R37: the water hides at least the minimum opacity of what is under it; owner 2026-12-27 (the
//   outline read as too definite): where no boundary line is drawn that floor eases in from the
//   boundary, over SHORE's depth or its pixels of water, whichever it meets first, so the shore
//   feathers into the ground and level shallow water, far from a shore by its own slope, keeps
//   the floor;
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
// The daylight the water mirrors while the sun is up: overhead, 25 degrees up, the horizon.
const vec3 DAY_TOP = vec3(0.14, 0.32, 0.68);
const vec3 DAY_MID = vec3(0.42, 0.64, 0.90);
const vec3 DAY_HORIZON = vec3(0.82, 0.88, 0.94);
const vec3 CLOUD = vec3(1.4);     // a sunlit cloud, over the display's white
const float CLOUD_COVER = 0.62;  // the cloud noise's value at a cloud's edge
const vec2 DAYLIGHT = vec2(2.6, 1.3); // the mirrored day's strength where ripples show, and far off
const float GLOSS = 0.35;        // the body is this much darker under a glossy reflection
const vec3 SUN = vec3(1.0, 0.96, 0.88);
const vec3 FOAM = vec3(0.93, 0.95, 0.95);
const vec3 SUN_GLOW = vec3(1.0, 0.86, 0.62); // globe_sky.frag's
const float GUST_SHADE = 0.17; // the far body darker under a gust, lighter in a slick, at most this
const float SLICK = 0.35;      // a slick mirrors this much more of the sky, ruffled water less
const vec2 STREAKS = vec2(14.0, 5.0); // the wind's streaks' widths, meters (three times as long)
const float CAPILLARY = 0.002; // the slope variance of the capillary waves no view resolves
const float SUN_POWER = 2.0;   // the mirrored sun's strength over the display's white
const vec2 RELIEF = vec2(1.2, 0.4); // the body's shade per unit a facet turns to the sun: seen
                                    // from above, and under a glossy reflection
const float CHOP_STRETCH = 2.2; // the chop's crests are this much longer across the wind
const float FINE_CELL = 0.19;   // the finest ripples' noise cell, meters
const float FINE_SLOPE = 0.045; // their slope per unit noise gradient
const vec2 SHORE = vec2(0.05, 8.0); // a shore with no line: the depth over the minimum (meters)
                                    // and the logical pixels of water its least opacity eases over
const float PI = 3.14159265358979;

// A lattice point's random bits; the lattice repeats every 4,096 cells (integer arithmetic, the
// same on every device; waterpass.cpp wraps the drifts at that period).
uint hashBits(ivec2 cell)
{
    uvec2 q = uvec2(cell & ivec2(4095));
    uint h = (q.x * 73856093u) ^ (q.y * 19349663u);
    h ^= h >> 13u;
    h *= 0x5bd1e995u;
    return h ^ (h >> 15u);
}

// A lattice point's value in [0, 1].
float hash(ivec2 cell)
{
    return float(hashBits(cell) & 0xffffffu) / 16777215.0;
}

// A lattice point's gradient, each component in [-1, 1].
vec2 hashGradient(ivec2 cell)
{
    uint h = hashBits(cell);
    return vec2(uvec2(h, h >> 12u) & 4095u) / 2047.5 - 1.0;
}

// Value noise with quintic smoothing: the value alone.
float noiseValue(vec2 p)
{
    vec2 i = floor(p);
    vec2 f = p - i;
    vec2 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    ivec2 c = ivec2(i);
    return mix(mix(hash(c), hash(c + ivec2(1, 0)), u.x),
               mix(hash(c + ivec2(0, 1)), hash(c + ivec2(1, 1)), u.x), u.y);
}

// Gradient noise with quintic smoothing: the value (about 0) and its gradient (per cell). Value
// noise's gradient vanishes at every lattice point, so its slopes draw the lattice.
vec3 noise(vec2 p)
{
    vec2 i = floor(p);
    vec2 f = p - i;
    vec2 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    vec2 du = 30.0 * f * f * (f * (f - 2.0) + 1.0);
    ivec2 c = ivec2(i);
    vec2 ga = hashGradient(c);
    vec2 gb = hashGradient(c + ivec2(1, 0));
    vec2 ge = hashGradient(c + ivec2(0, 1));
    vec2 gg = hashGradient(c + ivec2(1, 1));
    float a = dot(ga, f);
    vec2 k = vec2(dot(gb, f - vec2(1.0, 0.0)), dot(ge, f - vec2(0.0, 1.0))) - a;
    float k4 = dot(gg, f - 1.0) - a - k.x - k.y;
    return vec3(a + dot(k, u) + k4 * u.x * u.y,
                ga + u.x * (gb - ga) + u.y * (ge - ga) + u.x * u.y * (ga - gb - ge + gg) +
                    du * (k + k4 * u.yx));
}

// The ripples' slope (east, north) at planar position p, meters, and the wander's value there
// (0 to 1, the turbidity's). fades is the share of each wave the pixel resolves, chopFade the
// chop's and fineFade the finest ripples' (main's), which break the glitter up at close range. The
// wander (value noise at the turbidity's cell) shifts each wave along its heading (SHIFT, meters,
// neighbors opposite ways: under the wander's cell over its steepest slope, so a crest never closes
// into a ring) and gathers the waves into groups (GROUP scales a wave's height about 1, neighbors
// opposite ways: where one train is high the one crossing it is low), and the chop breaks the
// crests, the short waves' the most (BREAK). Without the groups and the breaks the four trains
// cross as a weave.
const vec4 SHIFT = vec4(0.6, -0.55, 0.5, -0.45);
const vec4 GROUP = vec4(1.6, -1.6, 1.3, -1.3);
const vec4 BREAK = vec4(1.3, -1.3, 4.6, -4.6);
vec3 rippleSlope(vec2 p, vec4 fades, float chopFade, float fineFade)
{
    float wander = noiseValue(p / water.flowRough.z + 3.0);
    float group = 2.0 * wander - 1.0;
    vec2 slope = vec2(0.0);
    float fine = 0.0;
    if (chopFade > 0.0) {
        // The chop in the wind's frame: its crests lie across the wind, as a breeze's ripples do.
        vec2 wind = water.exposure.zw;
        vec2 across = vec2(-wind.y, wind.x);
        vec2 q = p - water.chop.xy;
        vec3 chop = noise(vec2(dot(q, wind), dot(q, across) / CHOP_STRETCH) / water.chop.z);
        fine = chopFade * chop.x;
        slope = chopFade * water.chop.w * (chop.y * wind + chop.z / CHOP_STRETCH * across);
        if (fineFade > 0.0)
            slope += fineFade * FINE_SLOPE * noise(q / FINE_CELL + 31.0).yz;
    }
    // The four waves at once.
    vec4 height = clamp(1.0 + GROUP * group + BREAK * fine, 0.0, 2.5);
    vec4 along = water.waves[0] * p.x + water.waves[1] * p.y + SHIFT * group;
    vec4 tilt = fades * height * water.waves[3] * cos(water.waves[2] * along - water.phases);
    slope += vec2(dot(tilt, water.waves[0]), dot(tilt, water.waves[1]));
    return vec3(slope, wander);
}

// A sky's gradient by elevation over the horizon (radians), globe_sky.frag's stops: the sky's
// colors at the horizon, 28 % of the way up and overhead are the columns of stops.
vec3 skyAt(float elevation, mat3 stops)
{
    float t = clamp(elevation / (0.5 * PI), 0.0, 1.0);
    return t < 0.28 ? mix(stops[0], stops[1], t / 0.28)
                    : mix(stops[1], stops[2], (t - 0.28) / 0.72);
}

// The sky seen along a reflected ray by a surface of slope deviation sigma: daylight while the sun
// is up, the backdrop's sky (globe_sky.frag's) with it down; the gradient spread over the slopes
// (three samples two sigmas apart; one where the pixel resolves the ripples: a narrow spread of a
// gradient of straight pieces changes nothing), plus the sun's glow (globe_sky.frag's). clouds (0
// to 1) is the clouds' share: soft patches on a level layer that drifts with the gusts, blurred by
// the same slopes (an octave of finer ones would outline the ripples' flecks).
vec3 skySeen(vec3 reflected, vec3 up, vec3 sun, float sunUp, float sigma, float clouds)
{
    mat3 stops = mat3(mix(SKY_HORIZON, DAY_HORIZON, sunUp), mix(SKY_MID, DAY_MID, sunUp),
                      mix(SKY_TOP, DAY_TOP, sunUp));
    float elevation = asin(clamp(dot(reflected, up), -1.0, 1.0));
    vec3 sky = skyAt(elevation, stops);
    if (sigma > 0.02) {
        float spread = 2.5 * (sigma - 0.02); // from none, or the switch shows as a line
        sky = 0.5 * sky +
              0.25 * (skyAt(elevation + spread, stops) + skyAt(elevation - spread, stops));
    }
    if (clouds > 0.0) {
        vec2 q = vec2(dot(reflected, water.eastEye.xyz), dot(reflected, water.northEye.xyz)) * 1.4 /
                     (max(dot(reflected, up), 0.0) + 0.15) +
                 water.gust.xy / 500.0;
        float soft = 0.3 + 1.2 * sigma;
        sky = mix(sky, CLOUD,
                  0.85 * clouds *
                      smoothstep(CLOUD_COVER - soft, CLOUD_COVER + soft, noiseValue(q + 11.0)));
    }
    return sky + SUN_GLOW * sunUp * 0.35 * pow(max(dot(reflected, sun), 0.0), 40.0);
}

// Glitter a pixel cannot resolve twinkles: its facets flash one at a time. Cells the pixel's
// short side across (finest, meters) take turns on the twinkle's clock, each at its own pace: a
// cell is lit under a third of the time, three times as bright.
float twinkle(vec2 p, float finest)
{
    float h = hash(ivec2(floor(p / finest)));
    float turn = fract(h + water.exposure.y * (0.7 + 0.6 * fract(h * 7.13)));
    return 3.0 * smoothstep(0.0, 0.06, turn) * (1.0 - smoothstep(0.27, 0.33, turn));
}

// The wind on far water, from -1 in a slick to 1 where it ruffles the most: the gusts' patches
// (gust, the noise's value there) and the streaks they draw downwind, each fading out as it
// shrinks under three pixels. (The drift wraps at the patches' period, so the streaks step once in
// two days of the clock.)
float windStreaks(vec2 p, float gust, float pixelMeters)
{
    vec2 wind = water.exposure.zw;
    vec2 q = p - water.gust.xy;
    vec2 along = vec2(dot(q, wind) / 3.0, dot(q, vec2(-wind.y, wind.x)));
    vec2 share = clamp(STREAKS / (3.0 * pixelMeters) - 1.0, 0.0, 1.0) * vec2(0.8, 0.6);
    float ruffled = gust - 0.5;
    if (share.x > 0.0)
        ruffled += share.x * (noiseValue(along / STREAKS.x + 5.0) - 0.5);
    if (share.y > 0.0)
        ruffled += share.y * (noiseValue(along / STREAKS.y + 9.0) - 0.5);
    return clamp(1.6 * ruffled, -1.0, 1.0);
}

// Value noise's value, sampled along the flow map's two phases (still water: one place).
float flowNoise(vec2 p, vec2 velocity, float cell, float seed)
{
    return water.flow.z * noiseValue((p - velocity * water.flow.x) / cell + seed) +
           water.flow.w * noiseValue((p - velocity * water.flow.y) / cell + seed);
}

void main()
{
    // Before any discard: the derivatives need the whole quad.
    vec2 footprint = vec2(length(dFdx(planar)), length(dFdy(planar)));
    // A pixel's size on level water: by the facet's own slope it would jump at the cells' edges and
    // draw them as lines.
    float pixelMeters = max(footprint.x, footprint.y);
    if (water.viewport.w < 0.5) {
        vec3 ray = normalize(eyePosition);
        pixelMeters = length(eyePosition) * max(length(dFdx(ray)), length(dFdy(ray))) /
                      max(abs(dot(ray, water.upEye.xyz)), 0.02);
    }
    pixelMeters = max(pixelMeters, 1e-4);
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
    float gust = 0.5;
    if (waves > 0.0) {
        gust = noiseValue((planar - water.gust.xy) / water.gust.z);
        strength *= (1.0 + water.gust.w * (2.0 * gust - 1.0)) *
                    (1.0 + water.flowRough.x * smoothstep(0.0, water.flowRough.y, speed));
    }

    // What the pixel resolves of each wave, of the chop and of the turbidity: none of one under
    // three pixels long, all of a wave nine long (trains a few pixels long at full height read as
    // a woven cloth) and of the noises six.
    vec4 fades = vec4(0.0);
    float chopFade = 0.0;
    float fineFade = 0.0;
    float turbidFade = 0.0;
    if (strength > 0.0) {
        fades = clamp(2.0 * PI / water.waves[2] / (6.0 * pixelMeters) - 0.5, 0.0, 1.0);
        chopFade = clamp(water.chop.z / (3.0 * pixelMeters) - 1.0, 0.0, 1.0);
        fineFade = clamp(FINE_CELL / (3.0 * pixelMeters) - 1.0, 0.0, 1.0);
        turbidFade = clamp(water.flowRough.z / (3.0 * pixelMeters) - 1.0, 0.0, 1.0);
    }

    // The ripples and their wander, carried along the flow by two phases that take turns (one where
    // the water moves them under a tenth of a pixel); none of it where the pixel resolves none (a
    // far view).
    vec2 slope = vec2(0.0);
    float wander = 0.5;
    if (chopFade > 0.0 || turbidFade > 0.0 || any(greaterThan(fades, vec4(0.0)))) {
        vec3 ripples = rippleSlope(planar - velocity * water.flow.x, fades, chopFade, fineFade);
        if (speed * max(abs(water.flow.x), abs(water.flow.y)) > 0.1 * pixelMeters)
            ripples = water.flow.z * ripples +
                      water.flow.w * rippleSlope(planar - velocity * water.flow.y, fades, chopFade,
                                                 fineFade);
        slope = strength * ripples.xy;
        wander = ripples.z;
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
    vec4 waveVariance = 0.5 * water.waves[3] * water.waves[3];
    float chopVariance = 0.5 * water.chop.w * water.chop.w;
    float unseen = dot(waveVariance, 1.0 - fades) + (1.0 - chopFade) * chopVariance;
    // The share of the ripples the pixel cannot resolve (a mirror has none).
    float unresolved =
        strength > 0.0 ? unseen / (dot(waveVariance, vec4(1.0)) + chopVariance) : 0.0;
    float variance = 1e-4 + strength * strength * unseen;
    float sigma = sqrt(variance);
    float rough = smoothstep(0.0, 0.05, sigma);
    float cosine = max(dot(normal, toEye), 0.0);
    // Schlick's fifth power; by day the second: the daylight sky is far brighter than the display's
    // white, so its mirror image weighs more at a middling tilt (straight down it stays F0), and
    // the first where the pixel resolves no ripple, or far water is but a tint over its bed.
    float away = 1.0 - cosine;
    float away2 = away * away;
    float byDay = mix(away2, away, unresolved);
    float fresnel = 0.02 + 0.98 * mix(away2 * away2 * away, byDay, sunUp) * (1.0 - 0.4 * rough);
    float ruffled = unresolved > 0.0 ? unresolved * windStreaks(planar, gust, pixelMeters) : 0.0;
    fresnel = min(fresnel * (1.0 - SLICK * ruffled), 1.0);
    vec3 reflected = reflect(-toEye, normal);
    // By day the reflection takes over with the view's tilt, all of it from about 40 degrees.
    float byTilt = sunUp * clamp(4.0 * (1.0 - dot(up, toEye)), 0.0, 1.0);
    float gloss = byTilt * (1.0 - unresolved);
    float daylight = mix(1.0, mix(DAYLIGHT.x, DAYLIGHT.y, unresolved), byTilt);
    vec3 sky = skySeen(reflected, up, sun, sunUp, sigma, gloss);

    // The body: what is under the water fades with depth into its own color (twice as fast in a far
    // view); its turbidity (the wander's value) varies along the flow at the turbidity cell (fading
    // as a pixel outgrows it); the wind's streaks shade it where a pixel cannot resolve the ripples
    // that show them (a far view; up close the ripples do). Both only while the waves are on (a
    // mirror stays one color).
    float transmittance = exp(-depth * (1.0 + unresolved) / max(water.upEye.w, 1e-3));
    vec3 body = mix(water.shallow.rgb, water.deep.rgb, 1.0 - transmittance);
    if (waves > 0.0) {
        float turbidity = 2.0 * wander - 1.0;
        body *= 1.0 + water.flowRough.w * turbidFade * turbidity - GUST_SHADE * ruffled;
    }
    float s = water.sunEye.w;
    float facing = dot(normal, sun);
    float level = dot(up, sun);
    float lit = ((1.0 - s) + s * max(facing, 0.0)) / max((1.0 - s) + s * max(level, 0.0), 1e-3);
    // The ripples' relief, whatever the hillshade: a facet turned to the sun is lighter, one turned
    // away darker (level water keeps its color).
    lit *= max(1.0 + mix(RELIEF.x, RELIEF.y, gloss) * sunUp * (facing - level), 0.0) *
           (1.0 - GLOSS * gloss);

    // The sun mirrored into the eye: the probability of the facet that mirrors it (the capillary
    // waves spread it on rippled water, so a fleck is graded), its Fresnel, and the sun's
    // strength; it twinkles where a pixel resolves under half of the ripples (sooner, it speckles
    // the flecks of the ones it does); a soft shoulder rolls the highlight off
    // instead of clipping it.
    vec3 halfway = normalize(toEye + sun);
    float cosBeta = max(dot(normal, halfway), 1e-3);
    float cos2 = cosBeta * cosBeta;
    float spread = variance + strength * strength * CAPILLARY;
    float facets = exp(-(1.0 - cos2) / (cos2 * spread)) / (PI * spread);
    float aside = 1.0 - max(dot(toEye, halfway), 0.0);
    float aside2 = aside * aside;
    float facetFresnel = 0.02 + 0.98 * aside2 * aside2 * aside;
    float glint = water.planarOffset.w * sunUp * SUN_POWER * facetFresnel * facets /
                  (4.0 * cos2 * cos2 * max(cosine, 0.05));
    if (unresolved > 0.5)
        glint *= mix(1.0, twinkle(planar, max(min(footprint.x, footprint.y), 1e-4)),
                     2.0 * unresolved - 1.0);
    glint = glint / (1.0 + glint);

    // R37: the body hides at least the least opacity, so shallow water reads (far water half as
    // much again). Owner 2026-12-27: with no boundary line the floor eases in from the boundary.
    float least = min(water.edge.z * (1.0 + 0.45 * unresolved), 1.0);
    if (water.edge.y <= 0.0)
        least *= max(smoothstep(0.0, SHORE.x, over),
                     smoothstep(0.0, SHORE.y * water.viewport.z, inside));
    float absorbed = max(1.0 - transmittance, least);
    vec3 color = 1.0 - exp(-daylight * fresnel * sky) +
                 (1.0 - fresnel) * absorbed * body * lit * water.exposure.x +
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
