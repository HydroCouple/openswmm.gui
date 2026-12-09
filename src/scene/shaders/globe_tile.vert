#version 440

// 3D globe viewer P2, pass 3: places the shared 65 x 65 tile grid on the ellipsoid (plan section
// 4.5). The position is computed as an offset from the tile's anchor in a frame turned to the
// anchor's meridian, from small angles only; include/scene/globetilegeometry.h is the same
// computation in C++ and says why each step keeps float precision. In the flat frame the grid is
// a plane in canvas units.
//
// P3: each vertex is lifted along the ellipsoid normal by its height texel (the tile's own 65 x 65
// height tile, or the window of an ancestor's, read by texel and interpolated), weighted by the
// apron weight and exaggerated about the base height (R6); the skirt hangs below that.

layout(location = 0) in vec3 grid; // u (0 west), v (0 north), skirt (1 on the skirt ring)

layout(location = 0) out vec2 imageUv;
layout(location = 1) out vec2 lonLat;    // degrees (globe) or canvas x, y modulo the grid (flat)
layout(location = 2) out vec3 viewNormal;
layout(location = 3) out vec3 viewPosition;
layout(location = 4) out vec3 terrain; // hillshade factor, terrain height (m), apron weight

layout(std140, binding = 0) uniform Tile {
    mat4 mvp;       // clip from the tile frame
    mat4 modelView; // view from the tile frame
    vec4 shape;     // spanLon, spanY (radians; flat: width and height), cosh y0, sinh y0
    vec4 lat0;      // sin lat0, cos lat0, N0, s0
    vec4 tex;       // image uv offset (xy) and scale (zw)
    vec4 misc;      // texture layer, skirt depth (m), lon0 (deg; flat: x origin), lat0 (deg; flat: y origin)
    vec4 height;    // height texel window offset (xy) and scale (z), height layer (w)
} tile;

layout(std140, binding = 1) uniform Frame {
    vec4 viewport; // device width, height, device pixel ratio, flat frame (1)
    vec4 shading;  // graticule alpha, haze strength, haze start, haze end
    vec4 grid;     // grid spacing (degrees or canvas units), line width (logical px), unused, unused
    vec4 ground;   // flat frame ground color, unused
    vec4 relief;   // exaggeration, base height (m), flags (1 hillshade, 2 tint), opacity
    vec4 light;    // R30: the sun in the east-north-up frame (xyz), Lambert share of the shading
    vec4 exposure; // R38: the sun's brightness on what it lights, -, -, -
} frame;

// (height m, apron weight, slope east m/m, slope north m/m) per texel.
layout(binding = 3) uniform sampler2DArray heights;

// The height, weight and slopes at st (0..1 over the height tile), interpolated between texels.
vec4 heightAt(vec2 st, int layer)
{
    vec2 texel = clamp(st, 0.0, 1.0) * 64.0;
    ivec2 i0 = clamp(ivec2(floor(texel)), ivec2(0), ivec2(63));
    vec2 f = clamp(texel - vec2(i0), 0.0, 1.0);
    ivec2 i1 = i0 + 1;
    vec4 h00 = texelFetch(heights, ivec3(i0.x, i0.y, layer), 0);
    vec4 h10 = texelFetch(heights, ivec3(i1.x, i0.y, layer), 0);
    vec4 h01 = texelFetch(heights, ivec3(i0.x, i1.y, layer), 0);
    vec4 h11 = texelFetch(heights, ivec3(i1.x, i1.y, layer), 0);
    return mix(mix(h00, h10, f.x), mix(h01, h11, f.x), f.y);
}

// P3.3: the relief lit by the sun (R30: frame.light, default azimuth 315 degrees, 45 degrees up)
// as ambient + Lambert in the shading strength's proportion (default 0.35 + 0.65), normalized so
// level ground keeps the imagery's color, times the sun's brightness (R38: ground without heights
// too, so a terrain's edge shows no seam); 1 with hillshade off.
float sunBrightness()
{
    return mod(frame.relief.z, 2.0) < 1.0 ? 1.0 : frame.exposure.x;
}

float hillshadeOf(vec4 hw)
{
    if (mod(frame.relief.z, 2.0) < 1.0 || tile.height.w < 0.5)
        return sunBrightness();
    vec3 n = normalize(vec3(-hw.z * frame.relief.x, -hw.w * frame.relief.x, 1.0));
    vec3 sun = frame.light.xyz;
    float s = frame.light.w;
    float lit = ((1.0 - s) + s * max(dot(n, sun), 0.0)) / max((1.0 - s) + s * max(sun.z, 0.0), 1e-3);
    return sunBrightness() * mix(1.0, lit, hw.y);
}

out gl_PerVertex { vec4 gl_Position; };

const float A = 6378137.0;
const float E2 = 0.0066943799901413165;

float sinSmall(float x)
{
    float x2 = x * x;
    return abs(x) < 0.05 ? x * (1.0 - x2 / 6.0 * (1.0 - x2 / 20.0)) : sin(x);
}

float sinhSmall(float x)
{
    float x2 = x * x;
    return abs(x) < 0.05 ? x * (1.0 + x2 / 6.0 * (1.0 + x2 / 20.0)) : sinh(x);
}

float atanSmall(float t)
{
    float t2 = t * t;
    return abs(t) < 0.05 ? t * (1.0 - t2 * (1.0 / 3.0 - t2 * (1.0 / 5.0 - t2 / 7.0))) : atan(t);
}

void main()
{
    imageUv = tile.tex.xy + grid.xy * tile.tex.zw;
    // The skirt hides cracks between zoom levels; translucent (P3.3, R7) it would show through the
    // neighbors as a line along every tile edge, so it collapses onto the edge.
    float height = frame.relief.w < 0.999 ? 0.0 : -grid.z * tile.misc.y;
    vec3 p;
    vec3 n;
    terrain = vec3(sunBrightness(), 0.0, 0.0);
    if (frame.viewport.w < 0.5) {
        // P3: the relief, exaggerated about the base height, feathered by the apron weight to the
        // base: where there is no height (no terrain, no tile yet, weight 0) the surface is the
        // datum plane the model rests on, never the bare ellipsoid (HeightField::heightAt agrees).
        vec4 hw = heightAt(tile.height.xy + grid.xy * tile.height.z, int(tile.height.w + 0.5));
        height += frame.relief.y + hw.y * (hw.x - frame.relief.y) * frame.relief.x;
        terrain = vec3(hillshadeOf(hw), hw.x, hw.y);
    }
    if (frame.viewport.w > 0.5) {
        p = vec3((grid.x - 0.5) * tile.shape.x, (0.5 - grid.y) * tile.shape.y, height);
        n = vec3(0.0, 0.0, 1.0);
        lonLat = p.xy + tile.misc.zw;
    } else {
        float sinP0 = tile.lat0.x;
        float cosP0 = tile.lat0.y;
        float n0 = tile.lat0.z;
        float s0 = tile.lat0.w;
        float dLon = (grid.x - 0.5) * tile.shape.x;
        float dY = (0.5 - grid.y) * tile.shape.y;
        float sh = sinhSmall(0.5 * dY);
        float ch = sqrt(1.0 + sh * sh);
        float dPhi = 2.0 * atanSmall(sh / (tile.shape.z * ch + tile.shape.w * sh));
        float sHalf = sinSmall(0.5 * dPhi);
        float sD = sinSmall(dPhi);
        float dsin = cosP0 * sD - 2.0 * sinP0 * sHalf * sHalf;
        float dcos = -sinP0 * sD - 2.0 * cosP0 * sHalf * sHalf;
        float sinP = sinP0 + dsin;
        float cosP = cosP0 + dcos;
        float s = sqrt(1.0 - E2 * sinP * sinP);
        float nRadius = A / s;
        float dN = A * E2 * dsin * (sinP + sinP0) / (s * s0 * (s0 + s));
        float dR = nRadius * dcos + dN * cosP0;
        float dZ = (1.0 - E2) * (nRadius * dsin + dN * sinP0);
        float r = n0 * cosP0 + dR;
        float sL = sinSmall(0.5 * dLon);
        float sinL = sinSmall(dLon);
        float cosL = 1.0 - 2.0 * sL * sL;
        n = vec3(cosP * cosL, cosP * sinL, sinP);
        p = vec3(-2.0 * r * sL * sL + dR, r * sinL, dZ) + n * height;
        lonLat = vec2(tile.misc.z + degrees(dLon), tile.misc.w + degrees(dPhi));
    }
    viewNormal = mat3(tile.modelView) * n;
    viewPosition = (tile.modelView * vec4(p, 1.0)).xyz;
    gl_Position = tile.mvp * vec4(p, 1.0);
}
