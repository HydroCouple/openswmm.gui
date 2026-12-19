#version 440

// 3D globe viewer P4.6c: a flow-direction arrowhead, the triangle (L/2, 0), (-L/2, W/2),
// (-L/2, -W/2) in device pixels with its tip downstream, from its signed distance. Premultiplied out.
// P4.7 (R19): under it, its contrast casing, casingWidth wide.

layout(location = 0) in vec2 local;
layout(location = 1) flat in vec4 paint;
layout(location = 2) flat in vec2 extent; // half length, half width
layout(location = 3) flat in vec4 casing;  // straight RGBA
layout(location = 4) flat in float casingWidth;

layout(location = 0) out vec4 fragColor;

void main()
{
    float h = extent.x;
    float w = extent.y;
    // Outside the base, or outside the side through the tip and the corner on this side.
    vec2 n = normalize(vec2(w, 2.0 * h));
    float d = max(-local.x - h, dot(vec2(local.x - h, abs(local.y)), n));
    float coverage = clamp(0.5 - d, 0.0, 1.0);
    vec4 head = vec4(paint.rgb * paint.a, paint.a) * coverage;
    vec4 under = vec4(casing.rgb * casing.a, casing.a) * clamp(casingWidth + 0.5 - d, 0.0, 1.0);
    fragColor = head + under * (1.0 - head.a);
}
