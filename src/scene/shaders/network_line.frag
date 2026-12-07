#version 440

// 3D globe viewer P4a: a link or outline piece's coverage from its distance to the axis, with a
// round cap where the vertex shader extended the quad past an end; the selection pass draws its
// color over the casing, as the 2D renderer draws its two strokes. Premultiplied out.

layout(location = 0) in vec2 local;
layout(location = 1) flat in vec4 paint;
layout(location = 2) flat in vec4 casing;
layout(location = 3) flat in vec4 extent;

layout(location = 0) out vec4 fragColor;

void main()
{
    float len = extent.x;
    float dist = abs(local.y);
    if (local.x < 0.0)
        dist = length(local);
    else if (local.x > len)
        dist = length(vec2(local.x - len, local.y));
    vec4 top = vec4(paint.rgb * paint.a, paint.a) * clamp(extent.y + 0.5 - dist, 0.0, 1.0);
    vec4 under = vec4(0.0);
    if (extent.z > extent.y)
        under = vec4(casing.rgb * casing.a, casing.a) * clamp(extent.z + 0.5 - dist, 0.0, 1.0);
    fragColor = top + under * (1.0 - top.a);
}
