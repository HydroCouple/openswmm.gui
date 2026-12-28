#version 440

// The aquifer's water table: its color lit by the sun on the surface's own slope (the facet's
// normal from the eye position's screen derivatives, turned to the eye), or flat; triangles with a
// corner without a table are discarded. The draw's opacity scales it, premultiplied. Behind the
// ground (the draw that shows through a ground that is not opaque) the ground hides more of the
// table the thicker it lies over it, as soil would: a table near the surface shows through
// strongly, a deep one faintly (2026-12-27).

layout(location = 0) in vec3 eyePosition;
layout(location = 1) in float noTable;
layout(location = 2) in float cover;

layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform Table {
    mat4 viewFromAnchor;
    mat4 projection;
    vec4 upWorld;
    vec4 color;
    vec4 sunEye;
    vec4 depth;
} table;

const float BURIAL = 3.0; // meters of ground that hide 63 % of what a buried table can lose
const float BURIED = 0.3; // the share of a deeply buried table that still shows through

void main()
{
    if (noTable > 0.001)
        discard;
    vec3 n = normalize(cross(dFdx(eyePosition), dFdy(eyePosition)));
    if (dot(n, -eyePosition) < 0.0)
        n = -n;
    float lambert = max(dot(n, normalize(table.sunEye.xyz)), 0.0);
    float light = mix(1.0, 0.55 + 0.6 * lambert, clamp(table.sunEye.w, 0.0, 1.0));
    vec3 rgb = clamp(table.color.rgb * light, 0.0, 1.0);
    float alpha = clamp(table.color.a, 0.0, 1.0);
    if (table.depth.z > 0.5)
        alpha *= mix(BURIED, 1.0, exp(-max(cover, 0.0) / BURIAL));
    fragColor = vec4(rgb * alpha, alpha);
}
