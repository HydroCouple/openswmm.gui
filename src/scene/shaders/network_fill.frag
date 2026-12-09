#version 440

// 3D globe viewer (owner 2026-12-09): the water in a pipe. The eye ray against the piece's
// capsule (the intersection is network_solid.frag's, copied) cut by the water's surface: the
// plane through the levels over the axis's ends, level across the pipe. What shows is the wet
// part of the capsule's wall where the ray enters below the surface, else the surface itself
// where the ray, entering above it, comes down to it inside the capsule; both antialiased by
// screen derivatives. Writes its depth (reversed; a fringe at the farthest, as the solids) and is
// lit as the solids are. Premultiplied out. PF9: hatched where Qt's pattern paints, the hatch's
// color over the water's before the light.

layout(location = 0) in vec2 ndc;
layout(location = 1) flat in vec3 solidA;
layout(location = 2) flat in vec3 solidB;
layout(location = 3) flat in vec4 paint;
layout(location = 4) flat in vec3 levels;
layout(location = 5) flat in vec4 hatchPaint; // PF9: straight RGBA of the hatch's lines
layout(location = 6) flat in uvec2 hatchBits; // PF9: Qt's 8x8 pattern, rows 0-3 then 4-7

layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform Solid {
    mat4 viewFromAnchor;
    mat4 projection;
    vec4 viewport;
    vec4 up;
    vec4 style;
    vec4 depth;
    vec4 light;
    vec4 exposure;
} solid;

vec3 squash(vec3 p)
{
    return p - solid.up.w * dot(p, solid.up.xyz) * solid.up.xyz;
}

float cover(float inside, float perPixel, float extra)
{
    return clamp(inside / max(perPixel, 1e-9) + 0.5 + extra, 0.0, 1.0);
}

// PF9: whether Qt's pattern paints this fragment's logical pixel: 8x8 cells from the target's
// top-left, as QPainter tiles a brush from its origin; bit (row % 4) * 8 + column of the row's
// word. No antialiasing inside a cell, so the hatch is Qt's pixels.
bool hatched()
{
    if (hatchBits.x == 0u && hatchBits.y == 0u)
        return false;
    float top = solid.exposure.z > 0.5 ? solid.viewport.y - gl_FragCoord.y : gl_FragCoord.y;
    ivec2 pixel = ivec2(floor(vec2(gl_FragCoord.x, top) / solid.viewport.z));
    int column = pixel.x & 7;
    int row = pixel.y & 7;
    uint word = row < 4 ? hatchBits.x : hatchBits.y;
    return ((word >> uint((row & 3) * 8 + column)) & 1u) != 0u;
}

void main()
{
    bool ortho = solid.style.w > 0.5;
    vec2 eyeXY = vec2(ndc.x / solid.projection[0][0], ndc.y / solid.projection[1][1]);
    vec3 origin = ortho ? vec3(eyeXY, 0.0) : vec3(0.0);
    vec3 direction = ortho ? vec3(0.0, 0.0, -1.0) : vec3(eyeXY, -1.0);
    vec3 ro = squash(origin);
    vec3 rdRaw = squash(direction);
    float rayScale = length(rdRaw);
    vec3 rd = rdRaw / rayScale;
    float radius = levels.x;

    // The ray's closest approach to the axis (network_solid.frag's).
    vec3 ba = solidB - solidA;
    vec3 oa = ro - solidA;
    float baba = max(dot(ba, ba), 1e-12);
    float bard = dot(ba, rd);
    float baoa = dot(ba, oa);
    float rdoa = dot(rd, oa);
    float den = baba - bard * bard;
    float s = den > 1e-6 * baba ? clamp((baoa - bard * rdoa) / den, 0.0, 1.0) : 0.0;
    float t = max(s * bard - rdoa, 0.0);
    s = clamp((baoa + t * bard) / baba, 0.0, 1.0);
    vec3 onAxis = solidA + s * ba;
    vec3 onRay = ro + t * rd;
    vec3 fromAxis = onRay - onAxis;
    float dist = length(fromAxis);

    // Where the ray enters the capsule (network_solid.frag's): tIn along rd, and the normal there.
    float tIn = t;
    vec3 sideNormal = dist > 1e-9 ? fromAxis / dist : -rd;
    {
        vec3 oc = onRay - solidA;
        float baoc = dot(ba, oc);
        float b = baba * dot(rd, oc) - baoc * bard;
        float c = baba * dot(oc, oc) - baoc * baoc - radius * radius * baba;
        float h = b * b - den * c;
        if (h >= 0.0) {
            float y = s > 0.5 ? baba : 0.0;
            float t2 = 0.0;
            bool onSide = false;
            if (den > 1e-6 * baba) {
                t2 = (-b - sqrt(h)) / den;
                y = baoc + t2 * bard;
                onSide = y > 0.0 && y < baba;
            }
            if (onSide) {
                tIn = t + t2;
                sideNormal = (oc + t2 * rd - ba * (y / baba)) / radius;
            } else {
                vec3 end = y <= 0.0 ? oc : onRay - solidB;
                float eb = dot(rd, end);
                float eh = eb * eb - dot(end, end) + radius * radius;
                if (eh > 0.0) {
                    t2 = -eb - sqrt(eh);
                    tIn = t + t2;
                    sideNormal = (end + t2 * rd) / radius;
                }
            }
        }
    }

    // The water's surface: through the level over each end, level across the pipe; n points to
    // the dry side and f is the signed distance from the surface (wet where f <= 0).
    vec3 up = solid.up.xyz;
    vec3 line = ba + up * (levels.z - levels.y);
    vec3 n = up - line * (dot(up, line) / max(dot(line, line), 1e-12));
    float nLength = length(n);
    n = nLength > 1e-6 ? n / nLength : up;
    vec3 surfaceA = solidA + up * levels.y;
    float fIn = dot(ro + tIn * rd - surfaceA, n);
    float rdn = dot(rd, n);
    float tW = abs(rdn) > 1e-9 ? dot(surfaceA - ro, n) / rdn : -1.0;
    vec3 pW = ro + tW * rd;
    float sW = clamp(dot(pW - solidA, ba) / baba, 0.0, 1.0);
    float dW = length(pW - (solidA + sW * ba));

    // Every derivative before any branch or discard.
    float silhouette = cover(radius - dist, fwidth(dist), 0.0);
    float shore = cover(-fIn, fwidth(fIn), 0.0);
    float surfaceCover = cover(radius - dW, fwidth(dW), 0.0);
    float top = (rdn < 0.0 && tW > 0.0) ? surfaceCover : 0.0;
    float coverage = silhouette * max(shore, top);
    if (coverage <= 0.0)
        discard;

    bool viaSide = shore >= top;
    float along = viaSide ? tIn : tW;
    vec3 normal = viaSide ? sideNormal : n;
    // Lit as the solids (network_solid.frag): normals back to the displayed space through the
    // squash, the sun with a 30 % headlight share.
    vec3 displayed = normalize(squash(normal));
    vec3 toEye = ortho ? vec3(0.0, 0.0, 1.0) : normalize(-direction);
    float lit = 0.7 * max(dot(displayed, solid.light.xyz), 0.0) +
                0.3 * clamp(dot(displayed, toEye), 0.0, 1.0);
    vec4 water = vec4(paint.rgb * paint.a, paint.a);
    if (hatched())
        water = vec4(hatchPaint.rgb * hatchPaint.a, hatchPaint.a) + water * (1.0 - hatchPaint.a);
    float shade = ((1.0 - solid.light.w) + solid.light.w * lit) * solid.exposure.x;

    vec3 eyePoint = origin + direction * (along / rayScale);
    vec4 clip = solid.projection * vec4(eyePoint, 1.0);
    float windowDepth = clamp(solid.depth.x * (clip.z / clip.w) + solid.depth.y, 0.0, 1.0);
    gl_FragDepth = coverage >= 0.5 ? max(windowDepth, 2.0e-30) : 1.0e-30;
    fragColor = vec4(water.rgb * shade, water.a) * coverage;
}
