#version 440

// 3D globe viewer P5.2: a 2D mesh's display triangles standing on the bed. A vertex is its
// position relative to the chunk's anchor and a packed word: the cell (24 bits), the corner in
// its triangle (2 bits: the fragment's barycentric coordinates, for the edges) and which edges
// of the triangle are a quad's diagonal (3 bits, the same on the three vertices), and (C6b) the
// triangle's three edges in the edge textures, edges[k] opposite corner k (0xffffffff: none),
// and (Phase D) the display triangle whose corner it is (0xffffffff: a skirt wall), for the
// fields' corner values (mesh_field.frag). The cell's color and flags are fetched per fragment
// from textures (mesh_cells.frag).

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
} mesh;

out gl_PerVertex { vec4 gl_Position; };

void main()
{
    vec4 eye = mesh.viewFromAnchor * vec4(position, 1.0);
    eyePosition = eye.xyz;
    vec4 clip = mesh.projection * eye;
    clip.z = clip.z * (1.0 + mesh.depth.x) + mesh.depth.y * clip.w;
    gl_Position = clip;
    uint corner = (packed >> 24u) & 3u;
    barycentric = vec3(corner == 0u ? 1.0 : 0.0, corner == 1u ? 1.0 : 0.0, corner == 2u ? 1.0 : 0.0);
    cell = packed & 0xffffffu;
    diagonalMask = (packed >> 26u) & 7u;
    edgeIds = edges;
    triangleId = triangle;
}
