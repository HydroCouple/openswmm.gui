#version 440

// T3b (owner 2026-12-14): a storage unit's prism (network_prism.vert), its flat faces lit as
// network_solid.frag lights a solid (R30: the sun with a 30 % headlight share; R38: the sun's
// brightness). The depth is the triangle's own. Premultiplied out.

layout(location = 0) in vec3 eyePosition;
layout(location = 1) flat in vec4 paint;

layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform Solid {
    mat4 viewFromAnchor;
    mat4 projection;
    vec4 viewport;
    vec4 up;
    vec4 style; // -, -, -, orthographic (1)
    vec4 depth;
    vec4 light;    // R30: the sun in eye space (xyz), Lambert share of the shading
    vec4 exposure; // R38: the sun's brightness on the lit solids; the group drawn, -, -
} solid;

void main()
{
    if (paint.a <= 0.0)
        discard;
    vec3 toEye = solid.style.w > 0.5 ? vec3(0.0, 0.0, 1.0) : normalize(-eyePosition);
    vec3 normal = normalize(cross(dFdx(eyePosition), dFdy(eyePosition)));
    if (dot(normal, toEye) < 0.0)
        normal = -normal;
    float lit = 0.7 * max(dot(normal, solid.light.xyz), 0.0) +
                0.3 * clamp(dot(normal, toEye), 0.0, 1.0);
    vec3 rgb = paint.rgb * ((1.0 - solid.light.w) + solid.light.w * lit) * solid.exposure.x;
    fragColor = vec4(rgb * paint.a, paint.a);
}
