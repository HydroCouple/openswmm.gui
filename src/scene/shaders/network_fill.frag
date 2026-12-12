#version 440

// 3D globe viewer (owner 2026-12-09): the water in a pipe. The eye ray against the piece's
// capsule (the intersection is network_solid.frag's, copied) cut by the water's surface: the
// plane through the levels over the axis's ends, level across the pipe. What shows is the wet
// part of the capsule's wall where the ray enters below the surface, else the surface itself
// where the ray, entering above it, comes down to it inside the capsule; both antialiased by
// screen derivatives. Writes its depth (reversed; a fringe at the farthest, as the solids) and is
// lit as the solids are. Premultiplied out. PF9: hatched where Qt's pattern paints, the hatch's
// color over the water's before the light. N1: in a box or a trough the prism of its section
// (network_solid.frag's, closed: the water never shows the trough's open top), in an elliptic
// tube the capsule in its space squashed sideways.

layout(location = 0) in vec2 ndc;
layout(location = 1) flat in vec3 solidA;
layout(location = 2) flat in vec3 solidB;
layout(location = 3) flat in vec4 paint;
layout(location = 4) flat in vec3 levels;
layout(location = 5) flat in vec4 hatchPaint; // PF9: straight RGBA of the hatch's lines
layout(location = 6) flat in uvec2 hatchBits; // PF9: Qt's 8x8 pattern, rows 0-3 then 4-7
layout(location = 7) flat in vec3 shape;      // N1: kind (1 box, 2 trough, 3 elliptic), width, floor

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

// N1: p with its part along the unit \p lateral scaled by \p k (network_solid.frag's).
vec3 squashLateral(vec3 p, vec3 lateral, float k)
{
    return p - (1.0 - k) * dot(p, lateral) * lateral;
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
    float radius = levels.x;
    // N1: the section's kind and the piece's level direction across it (network_solid.frag's).
    int kind = int(shape.x + 0.5);
    vec3 lateral = vec3(0.0);
    float lateralScale = 1.0;
    if (kind > 0) {
        vec3 c = cross(solidB - solidA, solid.up.xyz);
        float cc = dot(c, c);
        if (cc > 1e-12 * max(dot(solidB - solidA, solidB - solidA), 1e-30))
            lateral = c * inversesqrt(cc);
        else
            kind = 0;
    }
    if (kind == 3 && shape.y > 0.0)
        lateralScale = 2.0 * radius / shape.y;
    bool prism = kind == 1 || kind == 2;
    vec3 ro = squashLateral(squash(origin), lateral, lateralScale);
    vec3 rdRaw = squashLateral(squash(direction), lateral, lateralScale);
    float rayScale = length(rdRaw);
    vec3 rd = rdRaw / rayScale;
    vec3 pa = squashLateral(solidA, lateral, lateralScale);
    vec3 pb = squashLateral(solidB, lateral, lateralScale);

    // The ray's closest approach to the axis (network_solid.frag's).
    vec3 ba = pb - pa;
    vec3 oa = ro - pa;
    float baba = max(dot(ba, ba), 1e-12);
    float bard = dot(ba, rd);
    float baoa = dot(ba, oa);
    float rdoa = dot(rd, oa);
    float den = baba - bard * bard;
    float s = den > 1e-6 * baba ? clamp((baoa - bard * rdoa) / den, 0.0, 1.0) : 0.0;
    float t = max(s * bard - rdoa, 0.0);
    s = clamp((baoa + t * bard) / baba, 0.0, 1.0);
    vec3 onAxis = pa + s * ba;
    vec3 onRay = ro + t * rd;
    vec3 fromAxis = onRay - onAxis;
    float dist = length(fromAxis);

    // Where the ray enters the capsule (network_solid.frag's): tIn along rd, and the normal there;
    // how far inside its silhouette the ray passes (edge), and whether between its ends.
    float tIn = t;
    vec3 sideNormal = dist > 1e-9 ? fromAxis / dist : -rd;
    float edge = radius - dist;
    float edgeEnds = 1.0;
    // N1: a box's or trough's prism, closed, from a to b (network_solid.frag's).
    float len = sqrt(baba);
    vec3 axisU = ba / len;
    vec3 upward = cross(lateral, axisU);
    float hw = 0.5 * shape.y;
    float hf = kind == 1 ? hw : 0.5 * shape.z;
    float hh = radius;
    vec2 wallN = normalize(vec2(2.0 * hh, hf - hw));
    float wallH = dot(wallN, vec2(hf, -hh));
    if (prism) {
        vec3 o3 = onRay - pa;
        vec3 o = vec3(dot(o3, lateral), dot(o3, upward), dot(o3, axisU));
        vec3 d = vec3(dot(rd, lateral), dot(rd, upward), dot(rd, axisU));
        vec2 sideN[4] = vec2[4](wallN, vec2(-wallN.x, wallN.y), vec2(0.0, -1.0), vec2(0.0, 1.0));
        float sideH[4] = float[4](wallH, wallH, hh, hh);
        float enter = -1e30;
        float leave = 1e30;
        int face = -1;
        for (int f = 0; f < 4; ++f) {
            float den = dot(sideN[f], d.xy);
            float gap = sideH[f] - dot(sideN[f], o.xy);
            if (abs(den) < 1e-9) {
                if (gap < 0.0)
                    enter = 1e30;
            } else if (den < 0.0) {
                if (gap / den > enter) {
                    enter = gap / den;
                    face = f;
                }
            } else {
                leave = min(leave, gap / den);
            }
        }
        float l2 = length(d.xy);
        if (l2 > 1e-6) {
            vec2 m = vec2(-d.y, d.x) / l2;
            float c = dot(m, o.xy);
            float over = max(hw * abs(m.x) + hh * m.y, hf * abs(m.x) - hh * m.y);
            float under = max(hw * abs(m.x) - hh * m.y, hf * abs(m.x) + hh * m.y);
            edge = -max(c - over, -c - under);
        } else {
            edge = -max(max(dot(sideN[0], o.xy), dot(sideN[1], o.xy)) - wallH, abs(o.y) - hh);
        }
        float tNear = l2 > 1e-6 ? -dot(o.xy, d.xy) / (l2 * l2) : 0.0;
        bool through = enter <= leave;
        float z0 = o.z + (through ? enter : tNear) * d.z;
        float z1 = o.z + (through ? leave : tNear) * d.z;
        edgeEnds = (max(z0, z1) >= 0.0 && min(z0, z1) <= len) ? 1.0 : 0.0;
        float tEnd = abs(d.z) > 1e-9 ? min(-o.z / d.z, (len - o.z) / d.z) : -1e30;
        float tHit = tNear;
        sideNormal = face >= 0 ? sideN[face].x * lateral + sideN[face].y * upward : -rd;
        if (through) {
            tHit = max(enter, tEnd);
            if (tEnd > enter)
                sideNormal = d.z > 0.0 ? -axisU : axisU;
        }
        tIn = t + tHit;
    } else {
        vec3 oc = onRay - pa;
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
                vec3 end = y <= 0.0 ? oc : onRay - pb;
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
    vec3 surfaceA = pa + up * levels.y;
    float fIn = dot(ro + tIn * rd - surfaceA, n);
    float rdn = dot(rd, n);
    float tW = abs(rdn) > 1e-9 ? dot(surfaceA - ro, n) / rdn : -1.0;
    vec3 pW = ro + tW * rd;
    float sW = clamp(dot(pW - pa, ba) / baba, 0.0, 1.0);
    // How far inside the section the ray meets the surface, and whether between the ends.
    float surfaceInside = radius - length(pW - (pa + sW * ba));
    float surfaceEnds = 1.0;
    if (prism) {
        vec3 q3 = pW - pa;
        vec2 q = vec2(dot(q3, lateral), dot(q3, upward));
        float zq = dot(q3, axisU);
        surfaceInside =
            -max(max(dot(wallN, q), dot(vec2(-wallN.x, wallN.y), q)) - wallH, abs(q.y) - hh);
        surfaceEnds = zq >= 0.0 && zq <= len ? 1.0 : 0.0;
    }

    // Every derivative before any branch or discard.
    float silhouette = cover(edge, fwidth(edge), 0.0) * edgeEnds;
    float shore = cover(-fIn, fwidth(fIn), 0.0);
    float surfaceCover = cover(surfaceInside, fwidth(surfaceInside), 0.0) * surfaceEnds;
    float top = (rdn < 0.0 && tW > 0.0) ? surfaceCover : 0.0;
    float coverage = silhouette * max(shore, top);
    if (coverage <= 0.0)
        discard;

    bool viaSide = shore >= top;
    float along = viaSide ? tIn : tW;
    vec3 normal = viaSide ? sideNormal : n;
    // Lit as the solids (network_solid.frag): normals back to the displayed space through the
    // squash, the sun with a 30 % headlight share.
    vec3 displayed = normalize(squash(squashLateral(normal, lateral, lateralScale)));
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
