#version 440

// 3D globe viewer (owner 2026-12-09): a prism's face in its feature's color (one RGBA8 per feature,
// 2,048 wide; alpha 0 draws nothing), lit by the sun on the face's normal (from the eye-space
// position's derivatives, turned to the eye) through the hillshade's normalization, so a level cap
// keeps its exact color and the walls shade; the rims (the edges whose mask bit is set) in the
// kind's outline, antialiased over the barycentric distance.

layout(location = 0) in vec3 eyePosition;
layout(location = 1) in vec3 barycentric;
layout(location = 2) flat in uint feature;
layout(location = 3) flat in uint edgeMask;

layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform Extrusion {
    mat4 viewFromAnchor;
    mat4 projection;
    vec4 viewport;
    vec4 up;
    vec4 light;
    vec4 edge;
    vec4 edgeColor;
    vec4 depth; // the vertex shader's
    vec4 exposure;
} extrusion;

layout(binding = 2) uniform sampler2D featureColors;

// Straight-alpha compositing of top over under.
vec4 over(vec4 top, vec4 under)
{
    float a = top.a + under.a * (1.0 - top.a);
    vec3 rgb = a > 0.0 ? (top.rgb * top.a + under.rgb * under.a * (1.0 - top.a)) / a : vec3(0.0);
    return vec4(rgb, a);
}

void main()
{
    // Derivatives before any branch.
    vec3 width = max(fwidth(barycentric), vec3(1e-6));
    vec3 normal = normalize(cross(dFdx(eyePosition), dFdy(eyePosition)));

    vec4 color = texelFetch(featureColors, ivec2(int(feature % 2048u), int(feature / 2048u)), 0);
    if (color.a <= 0.0)
        discard;

    vec3 toEye = extrusion.viewport.w > 0.5 ? vec3(0.0, 0.0, 1.0) : normalize(-eyePosition);
    if (dot(normal, toEye) < 0.0)
        normal = -normal;
    float s = extrusion.light.w;
    float lit = ((1.0 - s) + s * max(dot(normal, extrusion.light.xyz), 0.0)) /
                max((1.0 - s) + s * max(dot(extrusion.up.xyz, extrusion.light.xyz), 0.0), 1e-3);
    color.rgb *= lit * extrusion.exposure.x;

    // Device pixels from each rim.
    vec3 distance = barycentric / width;
    if ((edgeMask & 1u) == 0u)
        distance.x = 1e9;
    if ((edgeMask & 2u) == 0u)
        distance.y = 1e9;
    if ((edgeMask & 4u) == 0u)
        distance.z = 1e9;
    float nearest = min(distance.x, min(distance.y, distance.z));
    if (extrusion.edgeColor.a > 0.0 && extrusion.edge.x > 0.0) {
        float rim = 1.0 - smoothstep(extrusion.edge.x - 0.5, extrusion.edge.x + 0.5, nearest);
        color = over(vec4(extrusion.edgeColor.rgb, extrusion.edgeColor.a * rim), color);
    }
    fragColor = vec4(color.rgb * color.a, color.a);
}
