#version 440

// Owner 2026-12-10 (imagery on the Ground): with the 2D mesh bed the Ground, the tiles stand on
// the flat plane under the mesh and their imagery is painted onto the ground under each pixel
// instead (globe_tile_decal.frag), the mesh at its bed included. A tile is drawn as a prism: the
// hull of its eight corners, at the tile's u, v corners widened by the margin tile.slab.w, at the
// prism's low and high heights (tile.slab.y, tile.slab.z: the slab the fragment keeps, widened by
// the sag of the tile's curved surface under its chords), 36 vertices from gl_VertexIndex. The
// corners are placed as globe_tile.vert places the grid (globetilegeometry.h says why each step
// keeps float precision). The fragment shader keeps the faces turned away from the eye, so each
// ground pixel inside the prism is covered once.

layout(location = 0) out vec3 eyePosition;
layout(location = 1) flat out vec3 faceNormal; // the face's outward normal, eye space

layout(std140, binding = 0) uniform Tile
{
    mat4 mvp;          // clip from the tile frame
    mat4 modelView;    // view from the tile frame
    vec4 shape;        // spanLon, spanY (radians), cosh y0, sinh y0
    vec4 lat0;         // sin lat0, cos lat0, N0, s0
    vec4 tex;          // image uv offset (xy) and scale (zw)
    vec4 misc;         // texture layer, skirt depth (m), lon0 (deg), lat0 (deg)
    vec4 height;       // height texel window offset (xy) and scale (z), height layer (w)
    mat4 tileFromView; // the tile frame from eye space (the inverse of modelView)
    vec4 slab;         // the lowest ground height the decal paints (m), the prism's low and
                       // high heights (m), the prism's margin past the tile's edges (in u, v)
}
tile;

out gl_PerVertex
{
    vec4 gl_Position;
};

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

// The point at u (0 west, 1 east), v (0 north, 1 south), h meters over the ellipsoid, in the tile's
// frame: globe_tile.vert's placement.
vec3 tilePoint(float u, float v, float h)
{
    float sinP0 = tile.lat0.x;
    float cosP0 = tile.lat0.y;
    float n0 = tile.lat0.z;
    float s0 = tile.lat0.w;
    float dLon = (u - 0.5) * tile.shape.x;
    float dY = (0.5 - v) * tile.shape.y;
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
    vec3 n = vec3(cosP * cosL, cosP * sinL, sinP);
    return vec3(-2.0 * r * sL * sL + dR, r * sinL, dZ) + n * h;
}

// A corner by its bits: 1 east, 2 south, 4 high.
vec3 cornerAt(int c)
{
    float m = tile.slab.w;
    float u = (c & 1) != 0 ? 1.0 + m : -m;
    float v = (c & 2) != 0 ? 1.0 + m : -m;
    float h = (c & 4) != 0 ? tile.slab.z : tile.slab.y;
    return tilePoint(u, v, h);
}

// Six faces, two triangles each: low, high, west, east, north, south.
const int kCorners[36] = int[36](0, 1, 2, 1, 3, 2, 4, 5, 6, 5, 7, 6, 0, 2, 4, 2, 6, 4, 1, 3, 5, 3,
                                 7, 5, 0, 1, 4, 1, 5, 4, 2, 3, 6, 3, 7, 6);

void main()
{
    int first = (gl_VertexIndex / 6) * 6;
    vec3 p = cornerAt(kCorners[gl_VertexIndex]);
    vec3 a = cornerAt(kCorners[first]);
    vec3 b = cornerAt(kCorners[first + 1]);
    vec3 c = cornerAt(kCorners[first + 2]);
    vec3 n = normalize(cross(b - a, c - a));
    // Outward: away from the prism's center.
    vec3 center = tilePoint(0.5, 0.5, 0.5 * (tile.slab.y + tile.slab.z));
    if (dot(n, a - center) < 0.0)
        n = -n;
    faceNormal = mat3(tile.modelView) * n;
    eyePosition = (tile.modelView * vec4(p, 1.0)).xyz;
    gl_Position = tile.mvp * vec4(p, 1.0);
}
