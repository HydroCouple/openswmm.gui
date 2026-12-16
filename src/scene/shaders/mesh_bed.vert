#version 440

// Scalability S4 (2026-12-12): the 2D mesh at its bed, its depth alone, from the locator's tables
// (meshlocator.h): nothing per triangle on the GPU. One instanced draw of the drawn leaves (S4b:
// the instance's leaf index from their list, a per-instance attribute), gl_VertexIndex one corner
// of one of the leaf's kLeafTriangles records (three vertices each; a corner past the leaf's
// triangleCount, leaf texel 11, is clipped away). The record (binding 4) names its three
// leaf-local vertex entries; the entry's scene x, y come from the vertices texture (binding 3) and
// its displayed height about the leaf's mid height from the tables' fourth section (binding 18,
// the leaf's firstHeight, texel 11); the leaf's frame (texels 0-3, 7) places the corner in the
// world as mesh_locate.vert places the leaf's box. The fragment shader writes nothing: the color
// is masked off, the depth copied for the locator (mesh_locate.frag), which paints the cells.
// The depth carries the triangles' bias toward the eye (the Locate block's decal.xy).
// Seams (owner 2026-12-12): a corner another leaf shares (a leaf-local entry under the leaf's seam
// count, texel 13) stands at its one place, the seam point (the vertices texture from the leaf's
// first seam texel): the same float in every leaf, so their triangles meet without a crack.

layout(std140, binding = 0) uniform Locate {
    mat4 viewFromAnchor;
    mat4 projection;
    mat4 anchorFromEye;
    mat4 eyeFromClip;
    vec4 viewport;
    vec4 up;
    vec4 light;
    vec4 edge;
    vec4 edgeColor;
    vec4 selectionFill;
    vec4 selectionEdge;
    vec4 exposure;
    vec4 decal; // relative depth bias, additive bias (orthographic): the triangles' (mesh_cells.vert), -, -
    vec4 drape;
    vec4 grid;  // bins along a leaf's edge, texels per leaf, - (S4b), bed mode (1)
    vec4 stage;
} locate;

layout(location = 0) in uint drawnLeaf; // S4b: one per instance

#ifdef LOCATE_FORWARD
// Bed fix B-F (2026-12-15; mesh_bed_forward.vert.qsb): the near leaves' triangles a second time,
// after the depth copy, for the forward paint (mesh_locate.frag's LOCATE_FORWARD): the corner in
// eye space, its barycentric unit vector, the leaf and the record.
layout(location = 0) out vec3 eyePosition;
layout(location = 1) out vec3 barycentric;
layout(location = 2) flat out int leafIndex;
layout(location = 3) flat out uint recordIndex;
#endif
#ifdef LOCATE_VISIBILITY
// Lever B (2026-12-16; mesh_bed_visible.vert.qsb): the near leaves' triangles once, into
// MeshPass's own target before the frame's main pass: each corner hands on its triangle's id,
// leaf * kLeafTriangles + slot + 1 (0 for a slot past the leaf's triangles), which mesh_bed.frag
// writes; the depth is the one this shader always gives.
layout(location = 0) flat out uint visibleId;
#endif

layout(binding = 3) uniform sampler2D vertices;   // RGBA32F: two leaf vertex entries' scene x, y
layout(binding = 4) uniform usampler2D triangles; // RGBA32UI, one per record
layout(binding = 6) uniform sampler2D leaves;     // RGBA32F, 16 per leaf
layout(binding = 18) uniform usampler2D leafTables;

out gl_PerVertex { vec4 gl_Position; };

vec4 leafTexel(int leaf, int k)
{
    int i = leaf * int(locate.grid.y) + k;
    return texelFetch(leaves, ivec2(i % 4096, i / 4096), 0);
}

ivec2 wide(uint index)
{
    return ivec2(int(index % 4096u), int(index / 4096u));
}

vec2 vertexAt(uint entry)
{
    vec4 pair = texelFetch(vertices, wide(entry >> 1u), 0);
    return (entry & 1u) == 0u ? pair.xy : pair.zw;
}

uint offsetOf(vec2 halves)
{
    return uint(halves.x) | (uint(halves.y) << 16u);
}

void main()
{
    int leaf = int(drawnLeaf); // S4b: from the drawn leaves' list
    vec4 counts = leafTexel(leaf, 11); // firstHeight lo, hi, triangleCount, -
    uint k = uint(gl_VertexIndex) / 3u;
    if (k >= uint(counts.z + 0.5)) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0); // past the leaf's triangles: clipped away
#ifdef LOCATE_FORWARD
        eyePosition = vec3(0.0);
        barycentric = vec3(0.0);
        leafIndex = leaf;
        recordIndex = 0u;
#endif
#ifdef LOCATE_VISIBILITY
        visibleId = 0u;
#endif
        return;
    }
    vec4 offsets = leafTexel(leaf, 9);
    uint firstTriangle = offsetOf(offsets.xy);
    uint firstVertex = offsetOf(offsets.zw);
    uint firstHeight = offsetOf(counts.xy);
    uvec4 tri = texelFetch(triangles, wide(firstTriangle + k), 0);
    uint corner = uint(gl_VertexIndex) % 3u;
    uint local = corner == 0u ? (tri.x & 0xffffu) : (corner == 1u ? (tri.x >> 16u) : (tri.y & 0xffffu));
    vec2 xy = vertexAt(firstVertex + local);
    float h = uintBitsToFloat(texelFetch(leafTables, wide(firstHeight + local), 0).r);
    vec3 anchor = leafTexel(leaf, 0).xyz;
    vec3 mx = leafTexel(leaf, 1).xyz;
    vec3 my = leafTexel(leaf, 2).xyz;
    vec3 mh = leafTexel(leaf, 3).xyz;
    vec4 box = leafTexel(leaf, 7); // center x, center y, half x, half y
    vec4 seams = leafTexel(leaf, 13); // first seam texel lo, hi, seam count, slack
    vec3 p = float(local) < seams.z
                 ? texelFetch(vertices, wide(offsetOf(seams.xy) + local), 0).xyz
                 : anchor + mx * (xy.x - box.x) + my * (xy.y - box.y) + mh * h;
    vec4 clip = locate.projection * (locate.viewFromAnchor * vec4(p, 1.0));
    // Toward the eye by the triangles' bias (mesh_cells.vert), so a terrain or plane a hair above
    // the bed loses to the cells here as it does there; mesh_locate.frag takes the bias back.
    clip.z = clip.z * (1.0 + locate.decal.x) + locate.decal.y * clip.w;
    gl_Position = clip;
#ifdef LOCATE_FORWARD
    eyePosition = (locate.viewFromAnchor * vec4(p, 1.0)).xyz;
    barycentric = corner == 0u ? vec3(1.0, 0.0, 0.0)
                               : (corner == 1u ? vec3(0.0, 1.0, 0.0) : vec3(0.0, 0.0, 1.0));
    leafIndex = leaf;
    recordIndex = firstTriangle + k;
#endif
#ifdef LOCATE_VISIBILITY
    visibleId = uint(leaf) * 1024u + k + 1u; // MeshLocatorSnapshot::kLeafTriangles a leaf
#endif
}
