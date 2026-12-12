#version 440

// 3D globe viewer P4a: a node glyph from its shape's signed distance (device px), the fill under
// an outline centered on the edge, as the 2D renderer draws them (drawMarkerShape in
// src/render/markershape.cpp). B3 (owner 2026-12-09): every OpenSWMM::Render::MarkerShape value
// in the 2D proportions, screen up +y; the stroked Cross and XCross are their arms in the outline
// color (the 2D pen), as wide as the outline or a tenth of the size. Premultiplied out.
// P4.7 (R19): under it, its contrast casing, glyph.w wide outside the outline. R39: a ground
// glyph (a node's ring, often hollow) wears it as a band on both sides of the outline instead.
// mesh_vertex.vert feeds this shader too: a new input needs feeding there.

layout(location = 0) in vec2 local;
layout(location = 1) flat in vec4 fillColor;
layout(location = 2) flat in vec4 outlineColor;
layout(location = 3) flat in vec4 glyph;
layout(location = 4) flat in vec4 casingColor;
layout(location = 5) flat in float lying;

layout(location = 0) out vec4 fragColor;

const float PI = 3.14159265358979;

// Distance to the segment from a to b.
float segmentDistance(vec2 p, vec2 a, vec2 b)
{
    vec2 e = b - a;
    vec2 w = p - a;
    return length(w - e * clamp(dot(w, e) / dot(e, e), 0.0, 1.0));
}

// A regular n-gon of circumradius r; phase is the angle of its first edge's normal clockwise from
// screen up: 0 puts an edge on top, PI / n a vertex.
float polygonDistance(vec2 p, float r, int n, float phase)
{
    float an = PI / float(n);
    float a = atan(p.x, p.y) - phase;
    float sector = mod(a + an, 2.0 * an) - an;
    return length(p) * cos(sector) - r * cos(an);
}

// An n-pointed star: tips at radius r (one on top), notches at rInner.
float starDistance(vec2 p, float r, float rInner, int n)
{
    float an = PI / float(n);
    float a = atan(p.x, p.y);
    float sector = mod(a + an, 2.0 * an) - an;
    vec2 q = length(p) * vec2(sin(abs(sector)), cos(sector));
    vec2 tip = vec2(0.0, r);
    vec2 e = rInner * vec2(sin(an), cos(an)) - tip;
    vec2 w = q - tip;
    vec2 d = w - e * clamp(dot(w, e) / dot(e, e), 0.0, 1.0);
    return length(d) * sign(e.x * w.y - e.y * w.x);
}

// A right-pointing arrowhead fitting the box: (r, 0), (-0.6 r, -r), (-0.3 r, 0), (-0.6 r, r).
float arrowDistance(vec2 p, float r)
{
    vec2 v[4] = vec2[4](vec2(r, 0.0), vec2(-0.6 * r, -r), vec2(-0.3 * r, 0.0), vec2(-0.6 * r, r));
    float d = dot(p - v[0], p - v[0]);
    float s = 1.0;
    for (int i = 0; i < 4; ++i) {
        int j = (i + 3) % 4;
        vec2 e = v[j] - v[i];
        vec2 w = p - v[i];
        vec2 b = w - e * clamp(dot(w, e) / dot(e, e), 0.0, 1.0);
        d = min(d, dot(b, b));
        bvec3 c = bvec3(p.y >= v[i].y, p.y < v[j].y, e.x * w.y > e.y * w.x);
        if (all(c) || all(not(c)))
            s = -s;
    }
    return s * sqrt(d);
}

// A right-pointing isosceles triangle fitting the box: (r, 0), (-r, r), (-r, -r).
float triangleDistance(vec2 p, float r)
{
    return max(-p.x - r, (p.x - r + 2.0 * abs(p.y)) * 0.4472136);
}

// OpenSWMM::Render::MarkerShape; stroke is the Cross and XCross arms' width.
float shapeDistance(vec2 p, float r, int shape, float stroke)
{
    switch (shape) {
    case 1: // Square
        return max(abs(p.x), abs(p.y)) - r;
    case 2: // Triangle, right-pointing
        return triangleDistance(p, r);
    case 3: // Diamond
        return (abs(p.x) + abs(p.y) - r) * 0.70710678;
    case 4: // Star: five tips, one on top
        return starDistance(p, r, 0.4 * r, 5);
    case 5: // Cross: a stroked +
        return min(segmentDistance(p, vec2(0.0, -r), vec2(0.0, r)),
                   segmentDistance(p, vec2(-r, 0.0), vec2(r, 0.0))) -
               0.5 * stroke;
    case 6: { // Plus: a filled +, its arms 0.32 r wide
        float arm = 0.32 * r;
        return min(max(abs(p.x) - arm, abs(p.y) - r), max(abs(p.x) - r, abs(p.y) - arm));
    }
    case 7: // XCross: a stroked x, corner to corner
        return min(segmentDistance(p, vec2(-r, -r), vec2(r, r)),
                   segmentDistance(p, vec2(-r, r), vec2(r, -r))) -
               0.5 * stroke;
    case 8: // Pentagon, a vertex on top
        return polygonDistance(p, r, 5, PI / 5.0);
    case 9: // Hexagon, a vertex on top
        return polygonDistance(p, r, 6, PI / 6.0);
    case 10: // Arrow, right-pointing
        return arrowDistance(p, r);
    case 11: // EquilateralTriangle, a vertex on top
        return polygonDistance(p, r, 3, PI / 3.0);
    case 12: // HalfCircle, the flat side down
        return max(length(p) - r, -p.y);
    case 13: // TriangleDown
        return triangleDistance(vec2(-p.y, p.x), r);
    case 14: // Octagon, an edge on top
        return polygonDistance(p, r, 8, 0.0);
    case 15: // Hexagram: six tips, one on top
        return starDistance(p, r, 0.5774 * r, 6);
    case 16: // ArrowUp
        return arrowDistance(vec2(p.y, -p.x), r);
    case 17: // ArrowDown
        return arrowDistance(vec2(-p.y, p.x), r);
    case 18: // ArrowLeft
        return arrowDistance(vec2(-p.x, p.y), r);
    default: // Circle
        return length(p) - r;
    }
}

void main()
{
    int shape = int(glyph.z + 0.5);
    bool stroked = shape == 5 || shape == 7; // the 2D pen draws the arms: no outline band
    float outlineWidth = stroked ? 0.0 : glyph.y;
    float stroke = glyph.y > 0.0 ? glyph.y : max(1.0, 0.2 * glyph.x);
    float d = shapeDistance(local, glyph.x, shape, stroke);
    vec4 paint = stroked ? outlineColor : fillColor;
    vec4 fill = vec4(paint.rgb * paint.a, paint.a) * clamp(0.5 - d, 0.0, 1.0);
    vec4 edge = vec4(0.0);
    if (outlineWidth > 0.0)
        edge = vec4(outlineColor.rgb * outlineColor.a, outlineColor.a) *
               clamp(0.5 * outlineWidth + 0.5 - abs(d), 0.0, 1.0);
    vec4 shape4 = edge + fill * (1.0 - edge.a);
    vec4 casing = vec4(0.0);
    if (glyph.w > 0.0)
        casing = vec4(casingColor.rgb * casingColor.a, casingColor.a) *
                 clamp(0.5 * outlineWidth + glyph.w + 0.5 - (lying > 0.5 ? abs(d) : d), 0.0, 1.0);
    fragColor = shape4 + casing * (1.0 - shape4.a);
}
