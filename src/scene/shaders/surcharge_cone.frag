#version 440

// 3D globe viewer R40: a surcharge cone's color, lit as network_solid.frag lights a solid (R30):
// 70 % the sun and 30 % a headlight, the shading strength the Lambert share and the rest ambient,
// times R38's brightness. Premultiplied out.

layout(location = 0) flat in vec4 paint; // straight RGBA
layout(location = 1) in vec3 normal;     // world

layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform Cone {
    mat4 mvp;
    vec4 viewport;
    vec4 depth;
    vec4 relief;
    vec4 size;
    vec4 sun;      // toward the sun, world (xyz); the Lambert share of the shading
    vec4 eye;      // toward the eye, world (xyz); R38's brightness
} cone;

void main()
{
    vec3 n = normalize(normal);
    float lit = 0.7 * max(dot(n, cone.sun.xyz), 0.0) + 0.3 * clamp(dot(n, cone.eye.xyz), 0.0, 1.0);
    vec3 rgb = paint.rgb * ((1.0 - cone.sun.w) + cone.sun.w * lit) * cone.eye.w;
    fragColor = vec4(rgb * paint.a, paint.a);
}
