#version 440

// 3D globe viewer P4.8 (R26): the eye ray against a link's capsule or a node body's upright
// cylinder, in the squashed space network_solid.vert describes; coverage from the ray's distance
// to the solid in pixels (screen derivatives), the true depth, a headlight shade (full color
// where the surface faces the eye, darker toward its edges) and the casing outside the edge.
// A fragment the solid covers by less than half (its casing, its outermost fringe) is written
// at the farthest depth: any solid covers it, whatever the order, so the casing outlines the
// network against the scene and never one pipe against the next; network_layer.frag gives such
// a pixel the depth of the solid beside it. Premultiplied out.

layout(location = 0) in vec2 ndc;
layout(location = 1) in vec2 local;
layout(location = 2) flat in vec3 solidA;
layout(location = 3) flat in vec3 solidB;
layout(location = 4) flat in vec4 paint;
layout(location = 5) flat in vec4 casing;
layout(location = 6) flat in vec4 dims;
layout(location = 7) flat in float lengthPx;

layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform Solid {
    mat4 viewFromAnchor;
    mat4 projection;
    vec4 viewport;
    vec4 up;
    vec4 style;
    vec4 depth;
    vec4 light;          // R30: the sun in eye space (xyz), Lambert share of the shading
    vec4 exposure;       // R38: the sun's brightness on the lit solids; the group drawn (0 the
                         // opaque pieces, 1 the see-through walls' depth, 2 their color), -, -
} solid;

vec3 squash(vec3 p)
{
    return p - solid.up.w * dot(p, solid.up.xyz) * solid.up.xyz;
}

float cover(float inside, float perPixel, float extra)
{
    return clamp(inside / max(perPixel, 1e-9) + 0.5 + extra, 0.0, 1.0);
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

    float radius = dims.x;
    float wire = dims.y;
    float casingWidth = dims.z;
    bool body = dims.w > 0.5;

    // The wire: the piece's axis on the screen, as network_line.frag.
    float wireDist = abs(local.y);
    if (local.x < 0.0)
        wireDist = length(local);
    else if (local.x > lengthPx)
        wireDist = length(vec2(local.x - lengthPx, local.y));
    float wireCover = clamp(wire + 0.5 - wireDist, 0.0, 1.0);
    float wireCasing = clamp(wire + casingWidth + 0.5 - wireDist, 0.0, 1.0);

    // The ray's closest approach to the axis.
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

    float solidCover = 0.0;
    float solidCasing = 0.0;
    float hit = t;                                  // along rd, from ro
    vec3 normal = dist > 1e-9 ? fromAxis / dist : -rd; // squashed space
    if (radius > 0.0 && !body) {
        float perPixel = fwidth(dist);
        solidCover = cover(radius - dist, perPixel, 0.0);
        solidCasing = cover(radius - dist, perPixel, casingWidth);
        // The capsule, from the closest approach (small numbers: no cancellation far away).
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
                hit = t + t2;
                normal = (oc + t2 * rd - ba * (y / baba)) / radius;
            } else {
                vec3 end = y <= 0.0 ? oc : onRay - solidB;
                float eb = dot(rd, end);
                float eh = eb * eb - dot(end, end) + radius * radius;
                if (eh > 0.0) {
                    t2 = -eb - sqrt(eh);
                    hit = t + t2;
                    normal = (end + t2 * rd) / radius;
                }
            }
        }
    } else if (radius > 0.0) {
        // An upright flat-ended cylinder: its sides between its ends, and its two end disks.
        float len = sqrt(baba);
        vec3 axis = ba / len;
        float yd = dot(rd, axis);
        float yo = dot(oa, axis);
        vec3 rdp = rd - yd * axis;
        vec3 oap = oa - yo * axis;
        float a2 = dot(rdp, rdp);
        float tc = a2 > 1e-8 ? -dot(oap, rdp) / a2 : 0.0;
        vec3 radial = oap + tc * rdp;
        float dl = length(radial);
        float yc = yo + tc * yd;
        float perLine = fwidth(dl);
        float perAxis = fwidth(yc);
        float sideCover = min(cover(radius - dl, perLine, 0.0),
                              min(cover(yc, perAxis, 0.0), cover(len - yc, perAxis, 0.0)));
        float sideCasing = min(cover(radius - dl, perLine, casingWidth),
                               min(cover(yc, perAxis, casingWidth),
                                   cover(len - yc, perAxis, casingWidth)));
        if (a2 <= 1e-8)
            sideCover = sideCasing = 0.0;
        float diskCover = 0.0;
        float diskCasing = 0.0;
        float diskT = t;
        float diskSign = 0.0;
        if (abs(yd) > 1e-5) {
            for (int e = 0; e < 2; ++e) {
                float tp = ((e == 0 ? 0.0 : len) - yo) / yd;
                float rho = length(oap + tp * rdp);
                float perRho = fwidth(rho);
                // Seen edge on, the disk's radius changes fast up the screen and hardly across
                // it, so its edge across the screen is the cylinder's own.
                // A ray that grazes the disk's plane meets it far away: not the disk.
                bool near = tp > 0.0 && rho < 4.0 * radius;
                float c0 = near ? min(cover(radius - rho, perRho, 0.0),
                                      cover(radius - dl, perLine, 0.0))
                                : 0.0;
                float c1 = near ? min(cover(radius - rho, perRho, casingWidth),
                                      cover(radius - dl, perLine, casingWidth))
                                : 0.0;
                // The disk that faces the eye is the one the ray meets first.
                bool facing = (e == 0) == (yd > 0.0);
                if (facing) {
                    diskT = tp;
                    diskSign = e == 0 ? -1.0 : 1.0;
                }
                diskCover = max(diskCover, c0);
                diskCasing = max(diskCasing, c1);
            }
        }
        solidCover = max(sideCover, diskCover);
        solidCasing = max(sideCasing, diskCasing);
        // Where the ray enters: the side, unless it comes in through the facing disk.
        float rr = radius * radius - dl * dl;
        float sideT = (a2 > 1e-8 && rr > 0.0) ? tc - sqrt(rr / a2) : tc;
        float ySide = yo + sideT * yd;
        if (a2 > 1e-8 && rr > 0.0 && ySide >= 0.0 && ySide <= len) {
            hit = sideT;
            normal = (oap + sideT * rdp) / radius;
        } else if (diskSign != 0.0 && diskCover >= sideCover) {
            hit = diskT;
            normal = diskSign * axis;
        } else {
            hit = tc;
            normal = dl > 1e-9 ? radial / dl : -rd;
        }
    }

    float top = max(solidCover, wireCover);
    float under = max(solidCasing, wireCasing);
    if (under <= 0.0)
        discard;
    vec3 rgb = paint.rgb;
    float along = hit;
    if (solidCover >= wireCover && solidCover > 0.0) {
        // Back to the displayed space: normals go through the inverse transpose (the squash is
        // symmetric). R30: lit by the sun, with a 30 % headlight share so a pipe keeps its shape
        // when the sun is behind it; the shading strength is the Lambert share, the rest ambient.
        vec3 displayed = normalize(squash(normal));
        vec3 toEye = ortho ? vec3(0.0, 0.0, 1.0) : normalize(-direction);
        float lit = 0.7 * max(dot(displayed, solid.light.xyz), 0.0) +
                    0.3 * clamp(dot(displayed, toEye), 0.0, 1.0);
        rgb *= ((1.0 - solid.light.w) + solid.light.w * lit) * solid.exposure.x; // R38
    } else {
        along = t;
        if (radius > 0.0 && !body) {
            float across = clamp(wireDist / max(wire, 1e-3), 0.0, 1.0);
            rgb *= 0.45 + 0.55 * sqrt(1.0 - across * across);
        }
    }
    vec3 eyePoint = origin + direction * (along / rayScale);
    vec4 clip = solid.projection * vec4(eyePoint, 1.0);
    float windowDepth = clamp(solid.depth.x * (clip.z / clip.w) + solid.depth.y, 0.0, 1.0);
    // Reversed depth: the layer is cleared to 0, the farthest; 1e-30 is just in front of that.
    float written = top >= 0.5 ? max(windowDepth, 2.0e-30) : 1.0e-30;
    // Pipe fullness: the see-through walls' color pass is one step nearer than their depth pass
    // wrote, under a Greater test: only the nearest wall of a pixel passes, and only once, though
    // two pieces' shared end gives their fragments the same depth.
    if (solid.exposure.y > 1.5)
        written = uintBitsToFloat(floatBitsToUint(written) + 1u);
    gl_FragDepth = written;

    vec4 over = vec4(rgb * paint.a, paint.a) * top;
    vec4 below = vec4(casing.rgb * casing.a, casing.a) * under;
    // A see-through wall keeps its casing an outline: not over the water inside it.
    fragColor = over + below * (1.0 - (solid.exposure.y > 0.5 ? top : over.a));
}
