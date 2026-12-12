#version 440

// 3D globe viewer P4.8 (R26): the eye ray against a link's capsule or a node body's upright
// cylinder, in the squashed space network_solid.vert describes; coverage from the ray's distance
// to the solid in pixels (screen derivatives), the true depth, a headlight shade (full color
// where the surface faces the eye, darker toward its edges) and the casing outside the edge.
// A fragment the solid covers by less than half (its casing, its outermost fringe) is written
// at the farthest depth: any solid covers it, whatever the order, so the casing outlines the
// network against the scene and never one pipe against the next; network_layer.frag gives such
// a pixel the depth of the solid beside it. Premultiplied out.
//
// N1: a box or a trough is a prism along the piece (network_solid.vert's shape and ends): the ray
// against its faces in the piece's frame, its coverage across from the section's support function
// (how far the ray's line passes outside the section), hard at its ends so a piece meets the next
// without a seam; a trough seen through its open top shows the floor or wall behind. An elliptic
// tube is the capsule in a space squashed sideways by its depth over its width, where it is round.

layout(location = 0) in vec2 ndc;
layout(location = 1) in vec2 local;
layout(location = 2) flat in vec3 solidA;
layout(location = 3) flat in vec3 solidB;
layout(location = 4) flat in vec4 paint;
layout(location = 5) flat in vec4 casing;
layout(location = 6) flat in vec4 dims;
layout(location = 7) flat in float lengthPx;
layout(location = 8) flat in vec4 shape; // N1: kind (1 box, 2 trough, 3 elliptic), width, floor
layout(location = 9) flat in vec2 ends;  // N1: the run-ons past a and b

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

// N1: p with its part along the unit \p lateral scaled by \p k (an elliptic tube's space).
vec3 squashLateral(vec3 p, vec3 lateral, float k)
{
    return p - (1.0 - k) * dot(p, lateral) * lateral;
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

    float radius = dims.x;
    float wire = dims.y;
    float casingWidth = dims.z;
    bool body = dims.w > 0.5;

    // N1: the section's kind and the piece's level direction across it; an upright piece is round.
    int kind = int(shape.x + 0.5);
    vec3 lateral = vec3(0.0);
    float lateralScale = 1.0;
    if (kind > 0 && radius > 0.0 && !body) {
        vec3 c = cross(solidB - solidA, solid.up.xyz);
        float cc = dot(c, c);
        if (cc > 1e-12 * max(dot(solidB - solidA, solidB - solidA), 1e-30))
            lateral = c * inversesqrt(cc);
        else
            kind = 0;
    }
    if (kind == 3 && shape.y > 0.0)
        lateralScale = 2.0 * radius / shape.y;
    bool prism = (kind == 1 || kind == 2) && radius > 0.0 && !body;

    vec3 ro = squashLateral(squash(origin), lateral, lateralScale);
    vec3 rdRaw = squashLateral(squash(direction), lateral, lateralScale);
    float rayScale = length(rdRaw);
    vec3 rd = rdRaw / rayScale;
    vec3 pa = squashLateral(solidA, lateral, lateralScale);
    vec3 pb = squashLateral(solidB, lateral, lateralScale);

    // The wire: the piece's axis on the screen, as network_line.frag.
    float wireDist = abs(local.y);
    if (local.x < 0.0)
        wireDist = length(local);
    else if (local.x > lengthPx)
        wireDist = length(vec2(local.x - lengthPx, local.y));
    float wireCover = clamp(wire + 0.5 - wireDist, 0.0, 1.0);
    float wireCasing = clamp(wire + casingWidth + 0.5 - wireDist, 0.0, 1.0);

    // The ray's closest approach to the axis.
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

    float solidCover = 0.0;
    float solidCasing = 0.0;
    float hit = t;                                  // along rd, from ro
    vec3 normal = dist > 1e-9 ? fromAxis / dist : -rd; // squashed space
    if (prism) {
        // A prism along the piece: its section half its depth over and under the axis and its
        // width across (a trough's floor narrower, its top open), from a to b and on past each end
        // to a bend's mitre. The ray, from its closest approach to the axis (small numbers), in
        // the piece's frame: across, up the section, along.
        float len = sqrt(baba);
        vec3 axis = ba / len;
        vec3 upward = cross(lateral, axis);
        vec3 o3 = onRay - pa;
        vec3 o = vec3(dot(o3, lateral), dot(o3, upward), dot(o3, axis));
        vec3 d = vec3(dot(rd, lateral), dot(rd, upward), dot(rd, axis));
        float hw = 0.5 * shape.y;
        float hf = kind == 1 ? hw : 0.5 * shape.z;
        float hh = radius;
        // The sides, facing out: the two walls (upright in a box), the floor, the top.
        vec2 wallN = normalize(vec2(2.0 * hh, hf - hw));
        float wallH = dot(wallN, vec2(hf, -hh));
        vec2 sideN[4] = vec2[4](wallN, vec2(-wallN.x, wallN.y), vec2(0.0, -1.0), vec2(0.0, 1.0));
        float sideH[4] = float[4](wallH, wallH, hh, hh);
        float tIn = -1e30;
        float tOut = 1e30;
        int faceIn = -1;
        int faceOut = -1;
        for (int f = 0; f < 4; ++f) {
            float den = dot(sideN[f], d.xy);
            float gap = sideH[f] - dot(sideN[f], o.xy);
            if (abs(den) < 1e-9) {
                if (gap < 0.0)
                    tIn = 1e30; // alongside it, outside: missed
            } else if (den < 0.0) {
                if (gap / den > tIn) {
                    tIn = gap / den;
                    faceIn = f;
                }
            } else if (gap / den < tOut) {
                tOut = gap / den;
                faceOut = f;
            }
        }
        // How far the ray passes outside the section, across it: its line in the section's plane
        // against the support of the section's corners on either side; looking along the piece,
        // the point's distance.
        float l2 = length(d.xy);
        float outside;
        if (l2 > 1e-6) {
            vec2 m = vec2(-d.y, d.x) / l2;
            float c = dot(m, o.xy);
            float over = max(hw * abs(m.x) + hh * m.y, hf * abs(m.x) - hh * m.y);
            float under = max(hw * abs(m.x) - hh * m.y, hf * abs(m.x) + hh * m.y);
            outside = max(c - over, -c - under);
        } else {
            outside = max(max(dot(sideN[0], o.xy), dot(sideN[1], o.xy)) - wallH, abs(o.y) - hh);
        }
        // Along it, where the ray crosses the section (or passes nearest it) against the ends run
        // on to their mitres; hard, so a piece meets the next without a seam.
        float zA = -ends.x;
        float zB = len + ends.y;
        float tNear = l2 > 1e-6 ? -dot(o.xy, d.xy) / (l2 * l2) : 0.0;
        bool through = tIn <= tOut;
        float z0 = o.z + (through ? tIn : tNear) * d.z;
        float z1 = o.z + (through ? tOut : tNear) * d.z;
        float endCover = (max(z0, z1) >= zA && min(z0, z1) <= zB) ? 1.0 : 0.0;
        float perPixel = fwidth(outside);
        solidCover = min(cover(-outside, perPixel, 0.0), endCover);
        solidCasing = min(cover(-outside, perPixel, casingWidth), endCover);
        // Where it enters: by a side, or by an end.
        float tEndIn = -1e30;
        float tEndOut = 1e30;
        if (abs(d.z) > 1e-9) {
            float ta = (zA - o.z) / d.z;
            float tb = (zB - o.z) / d.z;
            tEndIn = min(ta, tb);
            tEndOut = max(ta, tb);
        }
        int face = tIn >= tEndIn ? faceIn : 4;
        float tHit = tNear;
        normal = face >= 0 && face < 4 ? sideN[face].x * lateral + sideN[face].y * upward
                                       : (d.z > 0.0 ? -axis : axis);
        if (max(tIn, tEndIn) <= min(tOut, tEndOut)) {
            tHit = max(tIn, tEndIn);
            // A trough entered by its open top or an end shows its inside: the floor or the wall
            // the ray leaves by, facing the eye; out by an end, nothing.
            if (kind == 2 && (face == 3 || face == 4)) {
                int exitFace = tOut <= tEndOut ? faceOut : 4;
                if (exitFace >= 0 && exitFace < 3) {
                    tHit = min(tOut, tEndOut);
                    normal = -(sideN[exitFace].x * lateral + sideN[exitFace].y * upward);
                } else {
                    solidCover = 0.0;
                    solidCasing = 0.0;
                }
            }
        }
        hit = t + tHit;
    } else if (radius > 0.0 && !body) {
        float perPixel = fwidth(dist);
        solidCover = cover(radius - dist, perPixel, 0.0);
        solidCasing = cover(radius - dist, perPixel, casingWidth);
        // The capsule, from the closest approach (small numbers: no cancellation far away).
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
                hit = t + t2;
                normal = (oc + t2 * rd - ba * (y / baba)) / radius;
            } else {
                vec3 end = y <= 0.0 ? oc : onRay - pb;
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
        vec3 displayed = normalize(squash(squashLateral(normal, lateral, lateralScale)));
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
