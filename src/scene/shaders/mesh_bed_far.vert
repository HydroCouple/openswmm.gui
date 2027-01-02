#version 440

// Scalability S4c (2026-12-12, the far level of detail at the bed): a far leaf's depth from its
// grid (meshlocator.h: kFarGrid x kFarGrid nodes over the leaf's box, their displayed bed heights
// about the leaf's mid height lowered under the true bed, the tables' fifth section from the
// leaf's firstGrid, texel 12) instead of its triangles: a leaf is drawn far only when its cells
// are under a pixel and the grid strays from the bed by under half of one (MeshPass::cullLeaves).
// One instanced draw of the far leaves and the near backstops (near leaves whose box meets a far
// one's; their indices from the drawn leaves' list, a per-instance attribute); gl_VertexIndex one
// corner of one of the grid's 2 x 8 x 8 triangles, each grid quad split from its low corner to
// its high one (the split the tables' tolerance was found for), then of its walls' 4 x 8 x 2: from
// the grid's edge along each side of the box down by the leaf's depth tolerance (texel 12), so a
// ray reaching the box under the grid meets a wall, and inside a box with a grid a ray stays over
// it (the depth over a leaf's cell then lies within its depth tolerance of the bed).
// Placed in the world as mesh_bed.vert places a leaf's triangles, with the same bias toward the
// eye; the fragment shader is mesh_bed.frag's (the depth alone). The locator (mesh_locate.frag)
// then finds the true cell under each pixel and paints it.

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

layout(location = 0) in uint drawnLeaf; // one per instance: a far leaf

layout(binding = 6) uniform sampler2D leaves; // RGBA32F, 16 per leaf
layout(binding = 18) uniform usampler2D leafTables;

out gl_PerVertex { vec4 gl_Position; };

const int kNodes = 9; // MeshLocatorSnapshot::kFarGrid
const int kQuads = kNodes - 1;

vec4 leafTexel(int leaf, int k)
{
    int i = leaf * int(locate.grid.y) + k;
    return texelFetch(leaves, ivec2(i % 4096, i / 4096), 0);
}

ivec2 wide(uint index)
{
    return ivec2(int(index % 4096u), int(index / 4096u));
}

uint offsetOf(vec2 halves)
{
    return uint(halves.x) | (uint(halves.y) << 16u);
}

void main()
{
    int leaf = int(drawnLeaf);
    int k = gl_VertexIndex / 3; // the triangle: the grid's, then the walls'
    int corner = gl_VertexIndex % 3;
    vec4 texel12 = leafTexel(leaf, 12); // firstGrid lo, hi, depth tolerance, -
    int i;
    int j;
    float down = 0.0; // a wall's foot lies this far under the grid's edge
    if (k < 2 * kQuads * kQuads) {
        int quad = k / 2;
        // (0, 0), (1, 0), (1, 1) below the quad's diagonal; (0, 0), (1, 1), (0, 1) above it.
        ivec2 corner2 = corner == 0 ? ivec2(0, 0)
                                    : (corner == 1 ? ((k & 1) == 0 ? ivec2(1, 0) : ivec2(1, 1))
                                                   : ((k & 1) == 0 ? ivec2(1, 1) : ivec2(0, 1)));
        i = quad % kQuads + corner2.x;
        j = quad / kQuads + corner2.y;
    } else {
        // A wall segment from node a to node b along one side: (a, b, b foot), (a, b foot,
        // a foot); the sides y = 0, x = max, y = max, x = 0 in turn.
        int w = k - 2 * kQuads * kQuads;
        int side = w / (2 * kQuads);
        int segment = (w % (2 * kQuads)) / 2;
        bool first = (w & 1) == 0;
        int along = segment + (first ? (corner >= 1 ? 1 : 0) : (corner == 1 ? 1 : 0));
        bool foot = first ? corner == 2 : corner >= 1;
        i = side == 0 ? along : (side == 1 ? kQuads : (side == 2 ? along : 0));
        j = side == 0 ? 0 : (side == 1 ? along : (side == 2 ? kQuads : along));
        down = foot ? max(texel12.z, 0.0) + 0.002 : 0.0;
    }
    uint firstGrid = offsetOf(texel12.xy);
    float h =
        uintBitsToFloat(texelFetch(leafTables, wide(firstGrid + uint(j * kNodes + i)), 0).r) - down;
    vec4 box = leafTexel(leaf, 7); // center x, center y, half x, half y
    vec2 local = vec2(-box.z + 2.0 * box.z * float(i) / float(kNodes - 1),
                      -box.w + 2.0 * box.w * float(j) / float(kNodes - 1));
    vec3 anchor = leafTexel(leaf, 0).xyz;
    vec3 mx = leafTexel(leaf, 1).xyz;
    vec3 my = leafTexel(leaf, 2).xyz;
    vec3 mh = leafTexel(leaf, 3).xyz;
    vec3 p = anchor + mx * local.x + my * local.y + mh * h;
    vec4 clip = locate.projection * (locate.viewFromAnchor * vec4(p, 1.0));
    clip.z = clip.z * (1.0 + locate.decal.x) + locate.decal.y * clip.w; // mesh_bed.vert's bias
    gl_Position = clip;
}
