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
//
// Owner 2026-12-10 (M5, the mesh on the ground as a decal; mesh.decal.x): as mesh_cells.frag, the
// fragment is one of a prism's around its triangle and stands for the ground point under its
// pixel, read back from the terrain's depth: the display is painted onto the terrain. The depth
// is left as the cells wrote it.

layout(location = 0) in vec3 eyePosition;
layout(location = 1) in vec3 barycentric;
layout(location = 2) flat in uint cell;
layout(location = 3) flat in uint diagonalMask;
layout(location = 4) flat in uvec3 edgeIds;
layout(location = 5) flat in uint triangleId;
layout(location = 6) flat in vec3 faceNormal; // M5: the prism face's outward normal, eye space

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
    mat4 anchorFromEye; // M5: the vertex shader's
    mat4 eyeFromClip;
    vec4 decal;
    vec4 anchorUp;
    vec4 drape;
} mesh;

layout(std140, binding = 5) uniform Field {
    vec4 mode;   // kind (0 colors, 1 bands, 2 isolines), level count, with values (1), source (S3; 0 corners here)
    vec4 limits; // cutoff, lower limit, upper limit, -
    vec4 below;  // Colors with values: under the lower limit
    vec4 levels[256]; // the level, its half width (logical px)
    vec4 colors[256]; // Bands: per band; Isolines: [0]
    vec4 range;       // S3 (mesh_locate.frag): the ramp's low, high, log floor, -
    vec4 above;       // S3: the ramp's above color
    uvec4 ramp[256];  // S3: the ramp, four packed premultiplied RGBA8 colors a texel
} field;

layout(binding = 6) uniform sampler2D cornerValues;
layout(binding = 7) uniform sampler2D cornerColors;
layout(binding = 8) uniform sampler2D triangleCorners; // M5: three RGBA32F per display triangle
layout(binding = 9) uniform sampler2D terrainDepth;    // M5: the terrain's depth this frame

vec3 cornerAt(uint index)
{
    return texelFetch(triangleCorners, ivec2(int(index % 4096u), int(index / 4096u)), 0).xyz;
}

vec4 cornerColor(uint index)
{
    return texelFetch(cornerColors, ivec2(int(index % 4096u), int(index / 4096u)), 0);
}

void main()
{
    if (triangleId == 0xffffffffu)
        discard;
    bool decal = mesh.decal.x > 0.5;
    bool orthographic = mesh.viewport.w > 0.5;
    vec3 bary = barycentric;
    vec3 eyeAt = eyePosition;
    float groundDepth = 0.0;
    bool inside = true;
    if (decal) {
        // M5: a face of the prism turned toward the eye is left; the one turned away covers the
        // ground under each of its pixels once.
        if ((orthographic ? faceNormal.z : -dot(faceNormal, eyePosition)) > 0.0)
            discard;
        // The ground under this pixel: the terrain's depth (reversed: 0 is the sky) back through
        // the projection and the view into the chunk's frame.
        groundDepth = texelFetch(terrainDepth, ivec2(gl_FragCoord.xy), 0).r;
        vec2 ndc = gl_FragCoord.xy / mesh.viewport.xy * 2.0 - 1.0;
        if (mesh.decal.w > 0.5)
            ndc.y = -ndc.y;
        float z = mesh.decal.z > 0.5 ? groundDepth : groundDepth * 2.0 - 1.0;
        vec4 eyeH = mesh.eyeFromClip * vec4(ndc, z, 1.0);
        eyeAt = eyeH.xyz / eyeH.w;
        vec3 ground = (mesh.anchorFromEye * vec4(eyeAt, 1.0)).xyz;
        // Its barycentric coordinates along the zenith against the triangle's corners, and its
        // height off their plane.
        vec3 c0 = cornerAt(3u * triangleId);
        vec3 c1 = cornerAt(3u * triangleId + 1u);
        vec3 c2 = cornerAt(3u * triangleId + 2u);
        vec3 zenith = mesh.anchorUp.xyz;
        vec3 e1 = c1 - c0;
        vec3 e2 = c2 - c0;
        vec3 q = ground - c0;
        vec3 f1 = e1 - zenith * dot(e1, zenith);
        vec3 f2 = e2 - zenith * dot(e2, zenith);
        vec3 fq = q - zenith * dot(q, zenith);
        float d11 = dot(f1, f1);
        float d12 = dot(f1, f2);
        float d22 = dot(f2, f2);
        float det = d11 * d22 - d12 * d12;
        float s = (d22 * dot(fq, f1) - d12 * dot(fq, f2)) / det;
        float t = (d11 * dot(fq, f2) - d12 * dot(fq, f1)) / det;
        bary = vec3(1.0 - s - t, s, t);
        float lift = dot(q, zenith) - s * dot(e1, zenith) - t * dot(e2, zenith);
        inside = groundDepth > 0.0 && all(greaterThanEqual(bary, vec3(-1e-4))) &&
                 abs(lift) <= mesh.decal.y;
    }
    vec4 corners =
        texelFetch(cornerValues, ivec2(int(triangleId % 2048u), int(triangleId / 2048u)), 0);
    float value = dot(bary, corners.xyz);
    // Before any discard: the derivatives need the whole quad.
    float perPixel = max(length(vec2(dFdx(value), dFdy(value))), 1e-20);
    vec3 normal = normalize(cross(dFdx(eyeAt), dFdy(eyeAt)));
    vec3 toEye = orthographic ? vec3(0.0, 0.0, 1.0) : normalize(-eyeAt);
    if (!inside)
        discard;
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
        vec4 color = bary.x * cornerColor(first) + bary.y * cornerColor(first + 1u) +
                     bary.z * cornerColor(first + 2u);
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
