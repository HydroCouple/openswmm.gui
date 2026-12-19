#version 440

// Scalability S2: the 2D mesh on the ground by a per-pixel cell locator (meshlocator.h).
// One box per drawn leaf of the locator, instanced (S4b: the instance's leaf index comes from
// the drawn leaves' list, a per-instance attribute; gl_VertexIndex one of 36 corners: six faces
// of two triangles), from the leaf texture (binding 6, RGBA32F,
// 16 texels per leaf): its anchor relative to the locator's anchor, its frame's columns (world
// per scene x, per scene y, per meter of height), its box (center, half extents) and its height
// band. The fragment shader (mesh_locate.frag) keeps the faces turned away from the eye and
// paints the ground under each of their pixels. S4c: a list entry's top bit says the leaf's box
// meets a far leaf's (its own included): far grids (mesh_bed_far.vert) may then give the depth
// over its cells, so its depth tolerance (texel 12) goes to the fragment shader, whose bed-plane
// test lets that much through. Bed fix B-F (2026-12-15): its second bit says the leaf's own
// triangles paint its cells (forward-shaded), so its box paints only past that test's own
// tolerance, where a grid gave the depth. Seams (owner 2026-12-12): at the bed (locate.grid.w)
// the box reaches the leaf's seam slack (texel 13) further across, as its triangles may with
// their seam corners at their seam points.

layout(location = 0) in uint drawnLeaf; // S4b: one per instance

layout(location = 0) out vec3 eyePosition;
layout(location = 1) flat out vec3 faceNormal; // outward, eye space
layout(location = 2) flat out int leafIndex;
layout(location = 3) flat out float farTolerance; // S4c: 0 for a leaf no far one meets
layout(location = 4) flat out uint gridOnly;       // B-F: 1 for a near leaf beside its triangles

layout(std140, binding = 0) uniform Locate {
    mat4 viewFromAnchor; // eye space from the locator's anchor frame
    mat4 projection;     // clip from eye space, with the backend's corrections
    mat4 anchorFromEye;  // the inverse of viewFromAnchor
    mat4 eyeFromClip;    // the inverse of projection
    vec4 viewport;       // device width, device height, device pixel ratio, orthographic (1)
    vec4 up;             // the zenith in eye space
    vec4 light;          // the sun in eye space (xyz), shading strength (0: unlit)
    vec4 edge;           // edge half width, selection outline half width, fade size (device px), -
    vec4 edgeColor;      // straight RGBA
    vec4 selectionFill;  // straight RGBA, over a selected cell
    vec4 selectionEdge;  // straight RGBA, along a selected cell's edges
    vec4 exposure;       // the sun's brightness on the lit face (1 unlit), -, -, -
    vec4 decal;          // -, -, 1 when clip depth runs 0 to 1, 1 when the rows run against clip y
    vec4 drape;          // the ground's push-back: meters, a share of the distance, ortho per meter
    vec4 grid;           // bins along a leaf's edge, texels per leaf, - (S4b), bed mode (S4)
    vec4 stage;          // draw the cells, field layers in this draw, draw the edges and selection, -
} locate;

layout(binding = 6) uniform sampler2D leaves;

out gl_PerVertex { vec4 gl_Position; };

vec4 leafTexel(int leaf, int k)
{
    int i = leaf * int(locate.grid.y) + k;
    return texelFetch(leaves, ivec2(i % 4096, i / 4096), 0);
}

// Corner bits: 1 +x, 2 +y, 4 +h. Faces: bottom, top, west, east, south, north.
const int kCorners[36] = int[36](0, 1, 3, 0, 3, 2, 4, 5, 7, 4, 7, 6, 0, 2, 6, 0, 6, 4, 1, 3, 7, 1,
                                 7, 5, 0, 1, 5, 0, 5, 4, 2, 3, 7, 2, 7, 6);

void main()
{
    int leaf = int(drawnLeaf & 0x3fffffffu); // S4b: from the drawn leaves' list
    vec3 anchor = leafTexel(leaf, 0).xyz;
    vec3 mx = leafTexel(leaf, 1).xyz;
    vec3 my = leafTexel(leaf, 2).xyz;
    vec3 mh = leafTexel(leaf, 3).xyz;
    vec4 box = leafTexel(leaf, 7);     // center x, center y, half x, half y
    vec4 heights = leafTexel(leaf, 8); // min, max about the mid height
    vec2 reach = box.zw + (locate.grid.w > 0.5 ? leafTexel(leaf, 13).w : 0.0); // seams: the slack
    int c = kCorners[gl_VertexIndex];
    vec3 local = vec3((c & 1) != 0 ? reach.x : -reach.x, (c & 2) != 0 ? reach.y : -reach.y,
                      (c & 4) != 0 ? heights.y : heights.x);
    vec3 p = anchor + mx * local.x + my * local.y + mh * local.z;
    int face = gl_VertexIndex / 6;
    vec3 n = face == 0 ? -mh : (face == 1 ? mh : (face == 2 ? -mx : (face == 3 ? mx : (face == 4 ? -my : my))));
    faceNormal = mat3(locate.viewFromAnchor) * normalize(n);
    vec4 eye = locate.viewFromAnchor * vec4(p, 1.0);
    eyePosition = eye.xyz;
    gl_Position = locate.projection * eye;
    leafIndex = leaf;
    farTolerance = (drawnLeaf & 0x80000000u) != 0u ? max(leafTexel(leaf, 12).z, 0.0) : 0.0;
    gridOnly = (drawnLeaf & 0x40000000u) != 0u ? 1u : 0u;
}
