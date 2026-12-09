#version 440

// 3D globe viewer P4a: a link or outline piece's coverage from its distance to the axis, with a
// round cap where the vertex shader extended the quad past an end; the selection pass draws its
// color over the casing, as the 2D renderer draws its two strokes. Premultiplied out. P4.4: the
// half width runs from a's to b's (a tube narrows as it recedes) and a tube is shaded as a
// cylinder seen from the eye: full color on its axis, darker toward its edges. B3: a dashed
// piece (an inlet connector) is on for 4/7 of each period from its start, a device pixel of
// antialiasing at each dash's ends, its casing dashed with it. PF8: a pattern code of 2 to 5 is
// Qt's exact pattern from the start, each dash's ends flat, square (half the width past) or round.

layout(location = 0) in vec2 local;
layout(location = 1) flat in vec4 paint;
layout(location = 2) flat in vec4 casing;
layout(location = 3) flat in vec4 extent;
layout(location = 4) flat in float shaded;
layout(location = 5) flat in float dashPeriod;
layout(location = 6) flat in vec2 strokeStyle; // PF8: pattern code, dash cap

layout(location = 0) out vec4 fragColor;

// PF8: a code's pattern length in line widths, as network_line.vert's dashUnits.
float dashUnits(int code)
{
    return code == 2 ? 6.0 : code == 3 ? 3.0 : code == 4 ? 9.0 : code == 5 ? 12.0 : 0.0;
}

// PF8: the i-th on-interval of a code's pattern, line widths from the period's start: Dash {4, 2},
// Dot {1, 2}, DashDot {4, 2, 1, 2}, DashDotDot {4, 2, 1, 2, 1, 2}; (0, 0): none.
vec2 dashOn(int code, int i)
{
    if (i == 0)
        return code == 3 ? vec2(0.0, 1.0) : vec2(0.0, 4.0);
    if (i == 1)
        return code >= 4 ? vec2(6.0, 7.0) : vec2(0.0);
    return code == 5 ? vec2(9.0, 10.0) : vec2(0.0);
}

// PF8: the coverage of a stroke half w wide (device px), \p across its coverage without the
// pattern, at local under the pattern's dashes over this period and its two neighbors (enough:
// a dash further off covers nothing a nearer one does not).
float patterned(float w, float across, int code, int cap)
{
    float unit = dashPeriod / dashUnits(code);
    float base = floor(local.x / dashPeriod) * dashPeriod;
    float grow = cap == 1 ? w : 0.0;
    float best = 0.0;
    for (int k = -1; k <= 1; ++k) {
        float origin = base + float(k) * dashPeriod;
        for (int i = 0; i < 3; ++i) {
            vec2 on = dashOn(code, i);
            if (on.y <= on.x)
                continue;
            float s = origin + on.x * unit - grow;
            float e = origin + on.y * unit + grow;
            float outside = max(s - local.x, local.x - e);
            float c = cap == 2 ? min(across, clamp(w + 0.5 - length(vec2(max(outside, 0.0), local.y)),
                                                   0.0, 1.0))
                               : across * clamp(0.5 - outside, 0.0, 1.0);
            best = max(best, c);
        }
    }
    return best;
}

void main()
{
    float len = extent.x;
    float inner = mix(extent.y, extent.z, len > 1e-4 ? clamp(local.x / len, 0.0, 1.0) : 0.0);
    float outer = inner + extent.w;
    float dist = abs(local.y);
    if (local.x < 0.0)
        dist = length(local);
    else if (local.x > len)
        dist = length(vec2(local.x - len, local.y));
    vec3 rgb = paint.rgb;
    if (shaded > 0.5) {
        float s = clamp(dist / max(inner, 1e-3), 0.0, 1.0);
        rgb *= 0.45 + 0.55 * sqrt(1.0 - s * s);
    }
    int code = int(strokeStyle.x + 0.5);
    int cap = int(strokeStyle.y + 0.5);
    bool exact = dashPeriod > 0.0 && code >= 2 && code <= 5;
    float dashed = 1.0;
    if (dashPeriod > 0.0 && !exact) {
        float along = mod(local.x, dashPeriod);
        float on = 4.0 / 7.0 * dashPeriod;
        dashed = clamp(along + 0.5, 0.0, 1.0) * clamp(on - along + 0.5, 0.0, 1.0);
    }
    float topCover = clamp(inner + 0.5 - dist, 0.0, 1.0);
    topCover = exact ? patterned(inner, topCover, code, cap) : topCover * dashed;
    vec4 top = vec4(rgb * paint.a, paint.a) * topCover;
    vec4 under = vec4(0.0);
    if (outer > inner) {
        float underCover = clamp(outer + 0.5 - dist, 0.0, 1.0);
        underCover = exact ? patterned(outer, underCover, code, cap) : underCover * dashed;
        under = vec4(casing.rgb * casing.a, casing.a) * underCover;
    }
    fragColor = top + under * (1.0 - top.a);
}
