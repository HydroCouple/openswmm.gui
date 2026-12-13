#version 440

// 3D globe viewer P2, pass 3: the tile's imagery over the ocean shading, the graticule (globe) or
// grid (flat frame), the limb shade and the haze, in the colors of the design spec section 12 and
// workplans/artifacts/3d-globe-viewer-2026-12-05/mock/scene_orbit.svg.
//
// The mock's ocean and shade are radial gradients centered up and left of the disc (0.38, 0.32 of
// its box, radius 0.8 of the box). A point of the visible hemisphere at disc position (x, y) / R has
// the view-space normal (x, y, ...), so the same gradient is a function of the view-space normal,
// which keeps it right at any range: from orbit it is the mock; close in, the normal hardly turns
// and the ocean is one shade.

layout(location = 0) in vec2 imageUv;
layout(location = 1) in vec2 lonLat;
layout(location = 2) in vec3 viewNormal;
layout(location = 3) in vec3 viewPosition;
layout(location = 4) in vec3 terrain; // hillshade factor, terrain height (m), apron weight

layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform Tile {
    mat4 mvp;
    mat4 modelView;
    vec4 shape;
    vec4 lat0;
    vec4 tex;
    vec4 misc;
    vec4 height;
} tile;

layout(std140, binding = 1) uniform Frame {
    vec4 viewport;
    vec4 shading;
    vec4 grid;
    vec4 ground;
    vec4 relief;
    vec4 light;    // R30: the sun in the east-north-up frame (xyz), Lambert share of the shading
    vec4 exposure; // R38: the sun's brightness on what it lights (globe_tile.vert); owner
                   // 2026-12-09: the drape margin (m), its share of the distance, the
                   // orthographic depth per meter (0: perspective)
} frame;

layout(binding = 2) uniform sampler2DArray imagery;
layout(binding = 4) uniform sampler2DArray masks; // P5.3: the terrain mask under a 2D mesh

const vec3 OCEAN_0 = vec3(0x17, 0x45, 0x6e) / 255.0;
const vec3 OCEAN_1 = vec3(0x0e, 0x2c, 0x4a) / 255.0;
const vec3 OCEAN_2 = vec3(0x07, 0x18, 0x2a) / 255.0;
const vec3 GRATICULE = vec3(0x9c, 0xc8, 0xee) / 255.0;
const vec3 HAZE = vec3(0x3b, 0x6f, 0x9c) / 255.0;
// P3.3 elevation tint: green at 0 m, tan at 500 m, white at 2,000 m.
const vec3 TINT_LOW = vec3(0.36, 0.62, 0.33);
const vec3 TINT_MID = vec3(0.82, 0.71, 0.51);
const vec3 TINT_HIGH = vec3(1.0, 1.0, 1.0);

// Coverage of a line of width w device pixels at distance d device pixels from its center.
float lineCoverage(float d, float w)
{
    return clamp(0.5 * w + 0.5 - d, 0.0, 1.0) * min(w, 1.0);
}

void main()
{
    // P5.3 (R1): inside a 2D mesh's footprint the terrain is left out where the mask is full;
    // the mesh's bed stands in for it (the mesh pass). Owner 2026-12-09: where it is half, the
    // terrain stays but goes back from the eye by the drape margin, so the cells draped on it
    // (flat between their corners) and what lies on them stay over its finer bumps. Reversed
    // depth: nearer is greater.
    float masked = texture(masks, vec3(imageUv, tile.misc.x)).r;
    if (masked > 0.75)
        discard;
    float depth = gl_FragCoord.z;
    if (masked > 0.25) {
        float distance = length(viewPosition);
        float margin = frame.exposure.y + frame.exposure.z * distance;
        depth = frame.exposure.w > 0.0 ? depth - margin * frame.exposure.w
                                       : depth * distance / (distance + margin);
    }
    gl_FragDepth = depth;
    vec4 image = texture(imagery, vec3(imageUv, tile.misc.x));
    vec3 color;
    float shade = 0.0;
    // P4.7 (R23): ground.a 0 is the surface color without the world, on the globe too.
    if (frame.viewport.w > 0.5 || frame.ground.a < 0.5) {
        color = frame.ground.rgb;
    } else {
        vec3 n = normalize(viewNormal);
        float d = length(n.xy - vec2(-0.24, 0.36)) / 1.6;
        color = d < 0.6 ? mix(OCEAN_0, OCEAN_1, d / 0.6) : mix(OCEAN_1, OCEAN_2, clamp((d - 0.6) / 0.4, 0.0, 1.0));
        shade = 0.62 * clamp((d - 0.45) / 0.55, 0.0, 1.0);
    }
    // Premultiplied imagery over the ground.
    color = color * (1.0 - image.a) + image.rgb;

    // P3.3: the elevation tint at 35 % under the imagery's alpha, then the hillshade.
    if (frame.relief.z >= 2.0) {
        float h = terrain.y;
        vec3 ramp = h < 500.0 ? mix(TINT_LOW, TINT_MID, clamp(h / 500.0, 0.0, 1.0))
                              : mix(TINT_MID, TINT_HIGH, clamp((h - 500.0) / 1500.0, 0.0, 1.0));
        color = mix(color, ramp, 0.35 * image.a * terrain.z);
    }
    color = min(color * terrain.x, vec3(1.0));

    float lineAlpha = frame.shading.x;
    if (lineAlpha > 0.0 && frame.grid.x > 0.0) {
        vec2 step = vec2(frame.grid.x);
        vec2 toLine = abs(fract(lonLat / step + 0.5) - 0.5) * step;
        vec2 pixels = toLine / max(fwidth(lonLat), vec2(1e-12));
        float w = frame.grid.y * frame.viewport.z;
        float coverage = max(lineCoverage(pixels.x, w), lineCoverage(pixels.y, w));
        color = mix(color, GRATICULE, coverage * lineAlpha);
    }

    color = mix(color, vec3(0.0), shade);

    if (frame.shading.y > 0.0) {
        float fog = frame.shading.y * smoothstep(frame.shading.z, frame.shading.w, length(viewPosition));
        color = mix(color, HAZE, fog);
    }
    // Owner 2026-12-12: the ground is solid. Its opacity (frame.relief.w) is how much it hides
    // what lies under it, which NetworkPass draws at 1 - it; P3.3's fade over the sky is gone.
    fragColor = vec4(color, 1.0);
}
