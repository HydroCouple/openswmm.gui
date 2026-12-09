#version 440

// 3D globe viewer Phase D (owner 2026-12-09, "Paint into drape"; at the bed): one display of a 2D
// results row (MeshFieldLayer) over the cells, per pixel as shadeMeshField() and 2D's
// scalarband.frag draw it. The value is the triangle's corner values (one RGBA32F texel per
// display triangle, w 1 when all three are set) mixed by the barycentric coordinates; Colors mix
// the three corners' premultiplied colors (three RGBA8 texels per triangle) and, with values,
// draw nothing at or below the cutoff and the below color under the lower limit; Bands draw the
// band of the levels at or below the value (nothing at or below the cutoff, under the lower
// limit or over the upper one; the top band saturates); Isolines draw within each level's half
// width (logical px, times the device pixel ratio) of it, measured by the value's change per
// device pixel and anti-aliased over one. Colors are premultiplied. Colors and Bands take the sun
// as the cells under them do (mesh_cells.frag's rule); the lines do not, as the edges.

layout(location = 0) in vec3 eyePosition;
layout(location = 1) in vec3 barycentric;
layout(location = 2) flat in uint cell;
layout(location = 3) flat in uint diagonalMask;
layout(location = 4) flat in uvec3 edgeIds;
layout(location = 5) flat in uint triangleId;

layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform Mesh {
    mat4 viewFromAnchor;
    mat4 projection;
    vec4 viewport; // device width, device height, device pixel ratio, orthographic (1)
    vec4 up;
    vec4 light;
    vec4 edge;
    vec4 edgeColor;
    vec4 selectionFill;
    vec4 selectionEdge;
    vec4 depth;
    vec4 exposure;
} mesh;

layout(std140, binding = 5) uniform Field {
    vec4 mode;   // kind (0 colors, 1 bands, 2 isolines), level count, with values (1), -
    vec4 limits; // cutoff, lower limit, upper limit, -
    vec4 below;  // Colors with values: under the lower limit
    vec4 levels[256]; // the level, its half width (logical px)
    vec4 colors[256]; // Bands: per band; Isolines: [0]
} field;

layout(binding = 6) uniform sampler2D cornerValues;
layout(binding = 7) uniform sampler2D cornerColors;

vec4 cornerColor(uint index)
{
    return texelFetch(cornerColors, ivec2(int(index % 2048u), int(index / 2048u)), 0);
}

void main()
{
    if (triangleId == 0xffffffffu)
        discard;
    vec4 corners =
        texelFetch(cornerValues, ivec2(int(triangleId % 2048u), int(triangleId / 2048u)), 0);
    float value = dot(barycentric, corners.xyz);
    // Before any discard: the derivatives need the whole quad.
    float perPixel = max(length(vec2(dFdx(value), dFdy(value))), 1e-20);
    vec3 normal = normalize(cross(dFdx(eyePosition), dFdy(eyePosition)));
    vec3 toEye = mesh.viewport.w > 0.5 ? vec3(0.0, 0.0, 1.0) : normalize(-eyePosition);
    if (dot(normal, toEye) < 0.0)
        normal = -normal;
    float s = mesh.light.w;
    float lit = mesh.exposure.x * ((1.0 - s) + s * max(dot(normal, mesh.light.xyz), 0.0)) /
                max((1.0 - s) + s * max(dot(mesh.up.xyz, mesh.light.xyz), 0.0), 1e-3);
    int kind = int(field.mode.x + 0.5);
    int count = int(field.mode.y + 0.5);
    if (kind == 0) {
        if (field.mode.z > 0.5) {
            if (corners.w < 0.5 || value <= field.limits.x)
                discard;
            if (value < field.limits.y) {
                if (field.below.a <= 0.0)
                    discard;
                fragColor = vec4(field.below.rgb * lit, field.below.a);
                return;
            }
        }
        uint first = triangleId * 3u;
        vec4 color = barycentric.x * cornerColor(first) + barycentric.y * cornerColor(first + 1u) +
                     barycentric.z * cornerColor(first + 2u);
        if (color.a <= 0.0)
            discard;
        fragColor = vec4(color.rgb * lit, color.a);
        return;
    }
    if (corners.w < 0.5)
        discard;
    if (kind == 2) {
        float coverage = 0.0;
        for (int i = 0; i < 256; ++i) {
            if (i >= count)
                break;
            float distancePx = abs(value - field.levels[i].x) / perPixel;
            float halfWidth = field.levels[i].y * mesh.viewport.z;
            coverage = max(coverage, clamp(halfWidth + 0.5 - distancePx, 0.0, 1.0));
        }
        if (coverage <= 0.0)
            discard;
        fragColor = field.colors[0] * coverage;
        return;
    }
    if (value < field.limits.y || value <= field.limits.x || value > field.limits.z)
        discard;
    int band = 0;
    for (int i = 0; i < 255; ++i) {
        if (i >= count)
            break;
        if (field.levels[i].x <= value)
            band = i + 1;
    }
    fragColor = vec4(field.colors[band].rgb * lit, field.colors[band].a);
}
