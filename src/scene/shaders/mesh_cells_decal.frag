#version 440

// 3D globe viewer P5.2: a cell's color from the colors texture (one RGBA8 per cell, 2,048 wide;
// alpha 0 draws nothing but the edges), its selection from the flags texture, mesh edges from the barycentric
// distance to the triangle's edges that are not a quad's diagonal (fading as the cells shrink on
// the screen), the 2D highlight fill and outline on selected cells, and the R30 sun on the face's
// normal (from the eye-space position's derivatives) through the tiles' hillshade normalization,
// so a level face keeps its color. C6b: when the colors carry per-edge strokes (mesh.edge.w),
// the nearest edge's own color and width come from the edge textures (2D's slope emphasis, the
// mesh layer's attribute colors and widths); alpha 0 there draws no edge. Phase D: with fields
// over the cells (mesh_field.frag), the cells draw alone first (mesh.exposure.y 1) and the edges
// and the selection again over the fields (2), so they stay on top as in 2D. Owner 2026-12-10: a
// 2D mesh layer's selected edges (the edge flags texture; mesh.exposure.z their stroke's half
// width, 0 for none) wear 2D's cyan highlight stroke (MeshPass::kSelectedEdge).
//
// Owner 2026-12-10 (M5, the mesh on the ground as a decal; mesh.decal.x): mesh_cells.frag's twin
// for the decal pipelines (MeshPass::ensureDecalPipelines), which writes the depth: the fragment
// is one of a prism's around its triangle (mesh_cells.vert). The faces turned toward the eye are
// left; for
// the one turned away the ground under the pixel is read back from the terrain's depth (binding
// 9), its barycentric coordinates taken along the zenith against the triangle's corners (binding
// 8), and the fragment stands for that ground point: outside the triangle, or farther off its
// plane than the slab's half height, nothing; inside, the cell's color, edges and selection as at
// the bed, lit by the ground's own slope, and the ground's depth pushed back by the drape margin
// (globe_tile.frag's half mask) so what lies on the cells stays over the terrain's finer bumps.
// A shader that writes gl_FragDepth writes it for every fragment, and a shader-written depth is
// not the rasterizer's bit for bit (the fields over the cells at the bed test GreaterOrEqual
// against it): at the bed the cells keep mesh_cells.frag, which writes none.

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
    vec4 viewport;
    vec4 up;
    vec4 light;
    vec4 edge;
    vec4 edgeColor;
    vec4 selectionFill;
    vec4 selectionEdge;
    vec4 depth; // the vertex shader's
    vec4 exposure;
    mat4 anchorFromEye; // M5: the vertex shader's
    mat4 eyeFromClip;
    vec4 decal;
    vec4 anchorUp;
    vec4 drape;
    // Owner 2026-12-12 (MeshPass putRing): the boundary conditions' ring and the coupled cells.
    vec4 ringColor[8];   // straight RGBA by ring code: 1-6 a BC type, 7 a boundary Wall
    vec4 ringWidth[2];   // their stroke widths (logical px), four a vector, by code
    vec4 coupledFill;    // straight RGBA, over a coupled cell
    vec4 coupledOutline; // straight RGBA, along a coupled cell's edges
    vec4 ring;           // the edge flags carry the ring (1), coupled outline half width (device px)
    // S5e E3'(b) (MeshPass putSlopeRule): the slope rule (edge.w 2): an edge whose slope (the
    // edgeWidths texture holds the geometry's) is over slope.x draws slopeWide slope.z px wide,
    // else slopeThin slope.y px (straight RGBA; logical px).
    vec4 slopeThin;
    vec4 slopeWide;
    vec4 slope;
} mesh;

layout(binding = 1) uniform sampler2D cellColors;
layout(binding = 2) uniform sampler2D cellFlags;
layout(binding = 3) uniform sampler2D edgeColors; // C6b: one straight RGBA per edge
layout(binding = 4) uniform sampler2D edgeWidths; // C6b: one width (logical px) per edge
layout(binding = 5) uniform sampler2D edgeFlags;  // Owner 2026-12-10: bit 0 selected; 2026-12-12: bits 1-3 the ring code

// Owner 2026-12-12: an edge's flags (bit 0 selected, bits 1-3 its ring code); 0 for none.
uint edgeFlagOf(uint id)
{
    if (id == 0xffffffffu)
        return 0u;
    return uint(texelFetch(edgeFlags, ivec2(int(id % 2048u), int(id / 2048u)), 0).r * 255.0 + 0.5);
}
layout(binding = 8) uniform sampler2D triangleCorners; // M5: three RGBA32F per display triangle
layout(binding = 9) uniform sampler2D terrainDepth;    // M5: the terrain's depth this frame

vec3 cornerAt(uint index)
{
    return texelFetch(triangleCorners, ivec2(int(index % 4096u), int(index / 4096u)), 0).xyz;
}

// Straight-alpha compositing of top over under.
vec4 over(vec4 top, vec4 under)
{
    float a = top.a + under.a * (1.0 - top.a);
    vec3 rgb = a > 0.0 ? (top.rgb * top.a + under.rgb * under.a * (1.0 - top.a)) / a : vec3(0.0);
    return vec4(rgb, a);
}

void main()
{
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
    // Before any discard: the derivatives need the whole quad.
    vec3 width = max(fwidth(bary), vec3(1e-6));
    vec3 slopeX = dFdx(eyeAt);
    vec3 slopeY = dFdy(eyeAt);
    if (!inside)
        discard;

    ivec2 texel = ivec2(int(cell % 2048u), int(cell / 2048u));
    int draw = int(mesh.exposure.y + 0.5); // Phase D: 0 all, 1 the cells alone, 2 the rest
    vec4 color = draw == 2 ? vec4(0.0) : texelFetch(cellColors, texel, 0);
    // A cell's flags: bit 0 selected, bit 1 coupled (owner 2026-12-12).
    uint cellFlag = uint(texelFetch(cellFlags, texel, 0).r * 255.0 + 0.5);
    bool selected = draw != 1 && (cellFlag & 1u) != 0u;
    bool coupled = draw != 1 && (cellFlag & 2u) != 0u;
    bool ring = draw != 1 && mesh.ring.x > 0.5;
    // Owner 2026-12-08: edges draw over cells that show no color, as in 2D.
    bool edges = draw != 1 && mesh.edgeColor.a > 0.0 && mesh.edge.x > 0.0;
    bool edgeSelection = draw != 1 && mesh.exposure.z > 0.0; // Owner 2026-12-10
    // M5: the decal writes the ground's depth under a cell that paints nothing there as well.
    if (color.a <= 0.0 && !selected && !edges && !edgeSelection && !decal && !coupled && !ring)
        discard;

    // Device pixels from each edge; a quad's diagonal is no edge.
    vec3 distance = bary / width;
    if ((diagonalMask & 1u) != 0u)
        distance.x = 1e9;
    if ((diagonalMask & 2u) != 0u)
        distance.y = 1e9;
    if ((diagonalMask & 4u) != 0u)
        distance.z = 1e9;
    float nearest = min(distance.x, min(distance.y, distance.z));
    // The triangle's size on the screen, about: edges fade out as it shrinks below the fade size.
    float extent = 1.0 / max(max(width.x, width.y), width.z);
    float fade = clamp(extent / max(mesh.edge.z, 1e-3) - 0.5, 0.0, 1.0);

    // The sun on the face, normalized so a level face keeps its color (globe_tile.frag's rule).
    vec3 normal = normalize(cross(slopeX, slopeY));
    vec3 toEye = orthographic ? vec3(0.0, 0.0, 1.0) : normalize(-eyeAt);
    if (dot(normal, toEye) < 0.0)
        normal = -normal;
    float s = mesh.light.w;
    float lit = ((1.0 - s) + s * max(dot(normal, mesh.light.xyz), 0.0)) /
                max((1.0 - s) + s * max(dot(mesh.up.xyz, mesh.light.xyz), 0.0), 1e-3);
    color.rgb *= lit * mesh.exposure.x; // R38: the sun's brightness

    // C6b: the nearest edge's own stroke when the colors carry one per edge.
    vec4 edgeColor = mesh.edgeColor;
    float edgeHalf = mesh.edge.x;
    uint nearestEdge = distance.x <= distance.y && distance.x <= distance.z
                           ? edgeIds.x
                           : (distance.y <= distance.z ? edgeIds.y : edgeIds.z);
    if (edges && mesh.edge.w > 0.5) {
        uint id = nearestEdge;
        if (id != 0xffffffffu) {
            ivec2 at = ivec2(int(id % 2048u), int(id / 2048u));
            if (mesh.edge.w > 1.5) { // S5e E3'(b): the slope rule
                bool steep = texelFetch(edgeWidths, at, 0).r > mesh.slope.x;
                edgeColor = steep ? mesh.slopeWide : mesh.slopeThin;
                edgeHalf = 0.5 * (steep ? mesh.slope.z : mesh.slope.y) * mesh.viewport.z;
            } else {
                edgeColor = texelFetch(edgeColors, at, 0);
                edgeHalf = 0.5 * texelFetch(edgeWidths, at, 0).r * mesh.viewport.z;
            }
        }
    }
    // Owner 2026-12-12: a boundary Wall's wireframe stroke in the Wall color (2D's pass 2b).
    if (edges && ring && ((edgeFlagOf(nearestEdge) >> 1u) & 7u) == 7u &&
        mesh.ringColor[7].a > 0.0)
        edgeColor = mesh.ringColor[7];
    if (edges && edgeColor.a > 0.0 && edgeHalf > 0.0) {
        float edgeMix = (1.0 - smoothstep(edgeHalf - 0.5, edgeHalf + 0.5, nearest)) * fade;
        color = over(vec4(edgeColor.rgb, edgeColor.a * edgeMix), color);
    }
    if (ring) {
        // Owner 2026-12-12: each boundary condition edge in its type's color and width at
        // every zoom, with or without the wireframe, not faded (2D's pass 2b).
        uvec3 codes = (uvec3(edgeFlagOf(edgeIds.x), edgeFlagOf(edgeIds.y),
                             edgeFlagOf(edgeIds.z)) >> 1u) & 7u;
        for (int k = 0; k < 3; ++k) {
            int code = int(codes[k]);
            if (code == 0 || code == 7 || mesh.ringColor[code].a <= 0.0)
                continue;
            float halfWidth = 0.5 * mesh.ringWidth[code / 4][code % 4] * mesh.viewport.z;
            float cover = 1.0 - smoothstep(halfWidth - 0.5, halfWidth + 0.5, distance[k]);
            color = over(vec4(mesh.ringColor[code].rgb, mesh.ringColor[code].a * cover), color);
        }
    }
    if (coupled) {
        // Owner 2026-12-12: a coupled cell's fill, then its outline along its edges (a quad's
        // diagonal is none), over the ring, as 2D draws its coupled cells.
        color = over(mesh.coupledFill, color);
        float outline = 1.0 - smoothstep(mesh.ring.y - 0.5, mesh.ring.y + 0.5, nearest);
        color = over(vec4(mesh.coupledOutline.rgb, mesh.coupledOutline.a * outline), color);
    }
    if (selected) {
        color = over(mesh.selectionFill, color);
        float outline = 1.0 - smoothstep(mesh.edge.y - 0.5, mesh.edge.y + 0.5, nearest);
        color = over(vec4(mesh.selectionEdge.rgb, mesh.selectionEdge.a * outline), color);
    }
    if (edgeSelection) {
        // The nearest selected edge of the triangle's (a diagonal is none), in 2D's cyan stroke
        // (SWMM2DMeshQSGRenderer's kSelEdgeColor, MeshPass::kSelectedEdge), not faded.
        float selectedDistance = 1e9;
        if ((edgeFlagOf(edgeIds.x) & 1u) != 0u)
            selectedDistance = min(selectedDistance, distance.x);
        if ((edgeFlagOf(edgeIds.y) & 1u) != 0u)
            selectedDistance = min(selectedDistance, distance.y);
        if ((edgeFlagOf(edgeIds.z) & 1u) != 0u)
            selectedDistance = min(selectedDistance, distance.z);
        float stroke =
            1.0 - smoothstep(mesh.exposure.z - 0.5, mesh.exposure.z + 0.5, selectedDistance);
        color = over(vec4(0.0, 0.784, 1.0, 0.922 * stroke), color);
    }
    if (color.a <= 0.0 && !decal)
        discard;
    fragColor = color.a > 0.0 ? vec4(color.rgb * color.a, color.a) : vec4(0.0);
    if (decal) {
        // M5: the ground goes back from the eye by the drape margin under the cells
        // (globe_tile.frag's half mask, for what lies on them).
        float range = length(eyeAt);
        float margin = mesh.drape.x + mesh.drape.y * range;
        gl_FragDepth = mesh.drape.z > 0.0 ? groundDepth - margin * mesh.drape.z
                                          : groundDepth * range / (range + margin);
    } else {
        gl_FragDepth = gl_FragCoord.z;
    }
}
