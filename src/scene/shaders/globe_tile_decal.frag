#version 440

// Owner 2026-12-10 (imagery on the Ground): a tile's imagery painted onto the ground under each
// pixel, for the Ground that is the 2D mesh bed (globe_tile_decal.vert says how the tile is drawn).
// The fragment is one of the tile's prism faces turned away from the eye: the ground under its
// pixel is read back from the terrain's depth (binding 9: the flat plane the tiles drew and the
// mesh at its bed, which drew its depth before the copy), taken back through the projection and
// the view into the tile's frame, and its longitude, latitude and height found by inverting the
// tile's placement (globe_tile.vert's series, anchor-relative, so float precision holds at every
// zoom): a tangent-plane estimate, then Newton steps with the forward placement. The ground's
// own height tells the plane (which keeps the imagery its tile drew) from the mesh over it
// (tile.slab.x, the plane plus a tolerance that grows with the distance to the eye); the image
// texel is the tile's at that longitude and
// latitude (the parent's window while the tile's own loads, tile.tex); the color is
// globe_tile.frag's for a tile without heights (the ground or ocean under the imagery, the sun on
// the ground's own slope from the eye position's derivatives, the limb shade, the haze, the
// display's opacity), written over the plane's pixel. No depth is written: the cells then draw
// their colors over it at their own depth. A tile without an image (slot 0, transparent) paints
// the ground's color alone, so the skirt under the mesh is ground, treated as the terrain is,
// with or without a basemap.

layout(location = 0) in vec3 eyePosition;
layout(location = 1) flat in vec3 faceNormal;

layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform Tile
{
    mat4 mvp;
    mat4 modelView;
    vec4 shape;
    vec4 lat0;
    vec4 tex;
    vec4 misc;
    vec4 height;
    mat4 tileFromView;
    vec4 slab;
}
tile;

layout(std140, binding = 1) uniform Frame
{
    vec4 viewport; // device width, height, device pixel ratio, flat frame (1)
    vec4 shading;  // graticule alpha, haze strength, haze start, haze end
    vec4 grid;
    vec4 ground;      // the ground color (alpha 1: the globe shows the ocean shading instead)
    vec4 relief;      // exaggeration, base height (m), flags (1 hillshade, 2 tint), opacity
    vec4 light;       // R30: the sun in the east-north-up frame (xyz), Lambert share of the shading
    vec4 exposure;    // R38: the sun's brightness, -, -, the orthographic depth per meter (0 in
                      // perspective)
    mat4 eyeFromClip; // eye space from the clip, for the ground under a pixel
    vec4 clip;        // 1 when clip depth runs 0 to 1, 1 when the fragment rows run against the
                      // clip's y, 1 in the over mode (owner 2026-12-12: the imagery above the
                      // mesh in the layer tree, the image alone, painted over the cells and the
                      // whole ground after the mesh draws), -
    vec4 sunEye;      // the sun in eye space (xyz)
    vec4 zenithEye;   // the zenith at the view's target in eye space (a level face's normal)
}
frame;

layout(binding = 2) uniform sampler2DArray imagery;
layout(binding = 9) uniform sampler2D terrainDepth;

const float A = 6378137.0;
const float E2 = 0.0066943799901413165;
const vec3 OCEAN_0 = vec3(0x17, 0x45, 0x6e) / 255.0;
const vec3 OCEAN_1 = vec3(0x0e, 0x2c, 0x4a) / 255.0;
const vec3 OCEAN_2 = vec3(0x07, 0x18, 0x2a) / 255.0;
const vec3 HAZE = vec3(0x3b, 0x6f, 0x9c) / 255.0;

float sinSmall(float x)
{
    float x2 = x * x;
    return abs(x) < 0.05 ? x * (1.0 - x2 / 6.0 * (1.0 - x2 / 20.0)) : sin(x);
}

// log(1 + x), exact in relative terms for small x.
float log1pSmall(float x)
{
    return abs(x) < 0.05 ? x * (1.0 - x * (0.5 - x * (1.0 / 3.0 - x * (0.25 - x / 5.0))))
                         : log(1.0 + x);
}

// globe_tile.vert's placement for a longitude and latitude offset from the tile's center and a
// height, in the tile's frame; n the ellipsoid normal there, dsin sin(lat) - sin(lat0), s the
// latitude's sqrt(1 - e^2 sin^2), nRadius the prime vertical radius.
vec3 tileAt(float dLon, float dPhi, float h, out vec3 n, out float dsin, out float cosP,
            out float s, out float nRadius)
{
    float sinP0 = tile.lat0.x;
    float cosP0 = tile.lat0.y;
    float n0 = tile.lat0.z;
    float s0 = tile.lat0.w;
    float sHalf = sinSmall(0.5 * dPhi);
    float sD = sinSmall(dPhi);
    dsin = cosP0 * sD - 2.0 * sinP0 * sHalf * sHalf;
    float dcos = -sinP0 * sD - 2.0 * cosP0 * sHalf * sHalf;
    float sinP = sinP0 + dsin;
    cosP = cosP0 + dcos;
    s = sqrt(1.0 - E2 * sinP * sinP);
    nRadius = A / s;
    float dN = A * E2 * dsin * (sinP + sinP0) / (s * s0 * (s0 + s));
    float dR = nRadius * dcos + dN * cosP0;
    float dZ = (1.0 - E2) * (nRadius * dsin + dN * sinP0);
    float r = n0 * cosP0 + dR;
    float sL = sinSmall(0.5 * dLon);
    float sinL = sinSmall(dLon);
    float cosL = 1.0 - 2.0 * sL * sL;
    n = vec3(cosP * cosL, cosP * sinL, sinP);
    return vec3(-2.0 * r * sL * sL + dR, r * sinL, dZ) + n * h;
}

void main()
{
    bool orthographic = frame.exposure.w > 0.0;
    // A face turned toward the eye is left; the one turned away covers the ground under each of
    // its pixels once.
    bool front = (orthographic ? faceNormal.z : -dot(faceNormal, eyePosition)) > 0.0;
    // The ground under this pixel (reversed depth: 0 is the sky), back through the projection and
    // the view into the tile's frame.
    float groundDepth = texelFetch(terrainDepth, ivec2(gl_FragCoord.xy), 0).r;
    vec2 ndc = gl_FragCoord.xy / frame.viewport.xy * 2.0 - 1.0;
    if (frame.clip.y > 0.5)
        ndc.y = -ndc.y;
    float z = frame.clip.x > 0.5 ? groundDepth : groundDepth * 2.0 - 1.0;
    vec4 eyeH = frame.eyeFromClip * vec4(ndc, z, 1.0);
    vec3 eyeAt = eyeH.xyz / eyeH.w;
    vec3 tp = (tile.tileFromView * vec4(eyeAt, 1.0)).xyz;

    // Its longitude and latitude offsets from the tile's center and its height: the tangent
    // plane's estimate at the center, then Newton steps with the forward placement.
    float sinP0 = tile.lat0.x;
    float cosP0 = tile.lat0.y;
    float s0 = tile.lat0.w;
    vec3 up0 = vec3(cosP0, 0.0, sinP0);
    vec3 north0 = vec3(-sinP0, 0.0, cosP0);
    float dLon = atan(tp.y, tile.lat0.z * cosP0 + tp.x);
    float dPhi = dot(tp, north0) / (A * (1.0 - E2) / (s0 * s0 * s0));
    float h = dot(tp, up0);
    vec3 n = up0;
    float dsin = 0.0;
    float cosP = cosP0;
    float s = s0;
    float nRadius = tile.lat0.z;
    vec3 q = vec3(0.0);
    for (int i = 0; i < 6; ++i) {
        vec3 p = tileAt(dLon, dPhi, h, n, dsin, cosP, s, nRadius);
        q = tp - p;
        if (dot(q, q) < 1.0e-8)
            break;
        vec3 east = normalize(vec3(-n.y, n.x, 0.0));
        vec3 north = cross(n, east);
        dLon += dot(q, east) / max((nRadius + h) * cosP, 1.0);
        dPhi += dot(q, north) / (A * (1.0 - E2) / (s * s * s) + h);
        h += dot(q, n);
    }
    // The tile's u from the longitude; v from the Mercator y, as the difference of
    // atanh(sin lat) and atanh(sin lat0) in small terms.
    float u = 0.5 + dLon / tile.shape.x;
    float dY = 0.5 * (log1pSmall(dsin / (1.0 + sinP0)) - log1pSmall(-dsin / (1.0 - sinP0)));
    float v = 0.5 - dY / tile.shape.y;
    vec2 uv = tile.tex.xy + vec2(u, v) * tile.tex.zw;
    // Before any discard: the texture's level and the derivatives need the whole quad.
    vec4 image = texture(imagery, vec3(uv, tile.misc.x));
    vec3 slopeX = dFdx(eyeAt);
    vec3 slopeY = dFdy(eyeAt);
    const float eps = 1.0e-5;
    // The over mode paints the whole ground, the plane and the terrain included, not the mesh's
    // slab alone.
    bool over = frame.clip.z > 0.5;
    // The ground's height comes back through the projection, the view and the tile's frame in
    // single precision: its error runs to some tens of ulps of the distances to the eye and to
    // the tile's center, decimeters where coarse tiles meet the horizon (owner 2026-12-15: dots
    // of the bed's image toward the horizon on a bare plane). The slab begins 4e-6 of those
    // distances above its tolerance (2e-6 left one limb pixel painted).
    float slabStart = tile.slab.x + 4.0e-6 * (length(eyeAt) + length(tp));
    bool inside = groundDepth > 0.0 && !front && dot(q, q) < 1.0 && (over || h > slabStart) &&
                  u >= -eps && u <= 1.0 + eps && v >= -eps && v <= 1.0 + eps;
    if (!inside)
        discard;

    // globe_tile.frag's color for a tile without heights; in the over mode the image alone, at
    // its own (premultiplied) alpha, over the cells already drawn.
    vec3 color;
    float shade = 0.0;
    float alpha = 1.0;
    if (over) {
        color = image.rgb;
        alpha = image.a;
    } else if (frame.viewport.w > 0.5 || frame.ground.a < 0.5) {
        color = frame.ground.rgb;
    } else {
        vec3 vn = normalize(mat3(tile.modelView) * n);
        float d = length(vn.xy - vec2(-0.24, 0.36)) / 1.6;
        color = d < 0.6 ? mix(OCEAN_0, OCEAN_1, d / 0.6)
                        : mix(OCEAN_1, OCEAN_2, clamp((d - 0.6) / 0.4, 0.0, 1.0));
        shade = 0.62 * clamp((d - 0.45) / 0.55, 0.0, 1.0);
    }
    if (!over)
        color = color * (1.0 - image.a) + image.rgb;
    // The sun on the ground's own slope, normalized so level ground keeps the imagery's color
    // (the tiles' hillshade rule; mesh_cells.frag's for the cells); 1 with the hillshade off.
    bool hillshade = mod(frame.relief.z, 2.0) >= 1.0;
    vec3 normal = normalize(cross(slopeX, slopeY));
    vec3 toEye = orthographic ? vec3(0.0, 0.0, 1.0) : normalize(-eyeAt);
    if (dot(normal, toEye) < 0.0)
        normal = -normal;
    float share = hillshade ? frame.light.w : 0.0;
    float lit =
        ((1.0 - share) + share * max(dot(normal, frame.sunEye.xyz), 0.0)) /
        max((1.0 - share) + share * max(dot(frame.zenithEye.xyz, frame.sunEye.xyz), 0.0), 1e-3);
    float brightness = hillshade ? frame.exposure.x : 1.0;
    color = min(color * lit * brightness, vec3(alpha));
    color = mix(color, vec3(0.0), shade);
    if (frame.shading.y > 0.0) {
        float fog = frame.shading.y * smoothstep(frame.shading.z, frame.shading.w, length(eyeAt));
        color = mix(color, HAZE * alpha, fog);
    }
    // Owner 2026-12-12: the ground is solid (globe_tile.frag); the over mode's image keeps its
    // own alpha (premultiplied).
    fragColor = vec4(color, alpha);
}
