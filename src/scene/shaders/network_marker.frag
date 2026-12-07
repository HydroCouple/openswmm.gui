#version 440

// 3D globe viewer P4a: a node glyph from its shape's signed distance (device px), the fill under
// an outline centered on the edge, as the 2D renderer draws them (appendMarkerShapeImpl and
// appendMarkerOutlineColored). Shapes other than these five draw as circles. Premultiplied out.

layout(location = 0) in vec2 local;
layout(location = 1) flat in vec4 fillColor;
layout(location = 2) flat in vec4 outlineColor;
layout(location = 3) flat in vec4 glyph;

layout(location = 0) out vec4 fragColor;

// OpenSWMM::Render::MarkerShape, with screen up +y.
float shapeDistance(vec2 p, float r, int shape)
{
    if (shape == 1) // Square
        return max(abs(p.x), abs(p.y)) - r;
    if (shape == 2) // Triangle, right-pointing: (r, 0), (-r, r), (-r, -r)
        return max(-p.x - r, (p.x - r + 2.0 * abs(p.y)) * 0.4472136);
    if (shape == 3) // Diamond
        return (abs(p.x) + abs(p.y) - r) * 0.70710678;
    if (shape == 11) { // EquilateralTriangle, up: (0, h), (r, -h / 2), (-r, -h / 2)
        float h = 1.1547005 * r;
        vec2 n = normalize(vec2(1.5 * h, r));
        return max(-p.y - 0.5 * h, dot(vec2(abs(p.x), p.y - h), n));
    }
    return length(p) - r; // Circle and the rest
}

void main()
{
    float outlineWidth = glyph.y;
    float d = shapeDistance(local, glyph.x, int(glyph.z + 0.5));
    vec4 fill = vec4(fillColor.rgb * fillColor.a, fillColor.a) * clamp(0.5 - d, 0.0, 1.0);
    vec4 edge = vec4(0.0);
    if (outlineWidth > 0.0)
        edge = vec4(outlineColor.rgb * outlineColor.a, outlineColor.a) *
               clamp(0.5 * outlineWidth + 0.5 - abs(d), 0.0, 1.0);
    fragColor = edge + fill * (1.0 - edge.a);
}
