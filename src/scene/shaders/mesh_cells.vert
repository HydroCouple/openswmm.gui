#version 440

// 3D globe viewer P5.2: a 2D mesh's display triangles standing on the bed. A vertex is its
// position relative to the chunk's anchor and a packed word: the cell (24 bits), the corner in
// its triangle (2 bits: the fragment's barycentric coordinates, for the edges) and which edges
// of the triangle are a quad's diagonal (3 bits, the same on the three vertices), and (C6b) the
// triangle's three edges in the edge textures, edges[k] opposite corner k (0xffffffff: none),
// and (Phase D) the display triangle whose corner it is (0xffffffff: a skirt wall), for the
// fields' corner values (mesh_field.frag). The cell's color and flags are fetched per fragment
// from textures (mesh_cells.frag).
//
// Owner 2026-12-10 (M5, the mesh on the ground as a decal; mesh.decal.x): a triangle is not drawn
// where it stands but as the eight faces of a prism around it, the slab's half height
// (mesh.decal.y) up and down the zenith: the top, the bottom and two triangles per side, one per
// instance (gl_InstanceIndex), each vertex from the triangle's three corners (the corners
// texture, three texels per display triangle). The fragment shaders keep the faces turned away
// from the eye and paint the ground under each of their pixels once.

layout(location = 0) in vec3 position;
layout(location = 1) in uint packed;
layout(location = 2) in uvec3 edges;
layout(location = 3) in uint triangle;

layout(location = 0) out vec3 eyePosition;
layout(location = 1) out vec3 barycentric;
layout(location = 2) flat out uint cell;
layout(location = 3) flat out uint diagonalMask;
layout(location = 4) flat out uvec3 edgeIds;
layout(location = 5) flat out uint triangleId;
layout(location = 6) flat out vec3 faceNormal; // M5: the prism face's outward normal, eye space

layout(std140, binding = 0) uniform Mesh {
    mat4 viewFromAnchor; // eye space from the chunk's anchor frame
    mat4 projection;     // clip from eye space, with the backend's corrections
    vec4 viewport;       // device width, device height, device pixel ratio, orthographic (1)
    vec4 up;             // the zenith in eye space (a level face's normal); unused
    vec4 light;          // R30: the sun in eye space (xyz), shading strength (0: unlit)
    vec4 edge;           // edge half width, selection outline half width, fade size (device
                         // px), C6b: 1 when the edge textures hold each edge's own stroke
    vec4 edgeColor;      // straight RGBA
    vec4 selectionFill;  // straight RGBA, over a selected cell
    vec4 selectionEdge;  // straight RGBA, along a selected cell's edges
    vec4 depth;          // relative bias, additive bias (orthographic), -, - (reversed depth:
                         // toward the eye; the mesh on the terrain, owner 2026-12-08)
    vec4 exposure;       // R38: the sun's brightness on the lit face (1 unlit), Phase D: the
                         // draw (0 all, 1 the cells alone, 2 the edges and selection alone), -, -
    mat4 anchorFromEye;  // M5: the inverse of viewFromAnchor
    mat4 eyeFromClip;    // M5: the inverse of projection
    vec4 decal;          // M5: 1 as a decal, the slab's half height (m), 1 when clip depth runs
                         // 0 to 1, 1 when the fragment rows run against the clip's y
    vec4 anchorUp;       // M5: the zenith at the chunk's anchor, in the anchor frame
    vec4 drape;          // M5: the ground's push-back under the cells: meters, a share of the
                         // distance, the orthographic depth per meter (0 in perspective)
} mesh;

layout(binding = 8) uniform sampler2D triangleCorners; // M5: three RGBA32F per display triangle

out gl_PerVertex { vec4 gl_Position; };

vec3 cornerAt(uint index)
{
    return texelFetch(triangleCorners, ivec2(int(index % 4096u), int(index / 4096u)), 0).xyz;
}

void main()
{
    uint corner = (packed >> 24u) & 3u;
    vec3 p = position;
    faceNormal = vec3(0.0);
    bool decal = mesh.decal.x > 0.5 && triangle != 0xffffffffu;
    if (decal) {
        vec3 c0 = cornerAt(3u * triangle);
        vec3 c1 = cornerAt(3u * triangle + 1u);
        vec3 c2 = cornerAt(3u * triangle + 2u);
        vec3 zenith = mesh.anchorUp.xyz;
        vec3 lift = zenith * mesh.decal.y;
        uint face = uint(gl_InstanceIndex);
        vec3 n;
        if (face == 0u) {
            p = (corner == 0u ? c0 : (corner == 1u ? c1 : c2)) + lift;
            n = zenith;
        } else if (face == 1u) {
            p = (corner == 0u ? c0 : (corner == 1u ? c1 : c2)) - lift;
            n = -zenith;
        } else {
            // Side (face - 2) / 2 runs from corner a to corner b; its two triangles: top a,
            // top b, bottom b, then top a, bottom b, bottom a.
            uint side = (face - 2u) / 2u;
            uint part = (face - 2u) % 2u;
            vec3 ca = side == 0u ? c0 : (side == 1u ? c1 : c2);
            vec3 cb = side == 0u ? c1 : (side == 1u ? c2 : c0);
            vec3 v1 = part == 0u ? cb + lift : cb - lift;
            vec3 v2 = part == 0u ? cb - lift : ca - lift;
            p = corner == 0u ? ca + lift : (corner == 1u ? v1 : v2);
            // Outward: across the side, turned by the triangle's winding about the zenith.
            float winding = dot(cross(c1 - c0, c2 - c0), zenith) < 0.0 ? -1.0 : 1.0;
            n = winding * normalize(cross(cb - ca, zenith));
        }
        faceNormal = mat3(mesh.viewFromAnchor) * n;
    }
    vec4 eye = mesh.viewFromAnchor * vec4(p, 1.0);
    eyePosition = eye.xyz;
    vec4 clip = mesh.projection * eye;
    if (!decal)
        clip.z = clip.z * (1.0 + mesh.depth.x) + mesh.depth.y * clip.w;
    gl_Position = clip;
    barycentric = vec3(corner == 0u ? 1.0 : 0.0, corner == 1u ? 1.0 : 0.0, corner == 2u ? 1.0 : 0.0);
    cell = packed & 0xffffffu;
    diagonalMask = (packed >> 26u) & 7u;
    edgeIds = edges;
    triangleId = triangle;
}
