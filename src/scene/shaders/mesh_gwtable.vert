#version 440

// The aquifer's water table as a surface in the 3D view. The vertices are the water's
// (mesh_water.vert's layout: a display triangle's corner at the bed, relative to the chunk's
// anchor, and its mesh vertex); the levels texture (RGBA32F, 2,048 wide) holds each vertex's table
// less its bed (negative below the ground) and 1 where it has a table (0: none; the value is then
// NaN, which this shader never reads). The corner moves along the chunk's up by that difference,
// scaled as the relief scales heights; a corner without a table marks its triangles for discard.

layout(location = 0) in vec3 position;
layout(location = 1) in uint vertexId;

layout(location = 0) out vec3 eyePosition;
layout(location = 1) out float noTable;
layout(location = 2) out float cover; // meters of ground over the table

layout(std140, binding = 0) uniform Table {
    mat4 viewFromAnchor; // eye space from the chunk's anchor frame
    mat4 projection;     // clip from eye space, with the backend's corrections
    vec4 upWorld;        // the chunk's up (world), world height per meter
    vec4 color;          // straight RGB, opacity of this draw
    vec4 sunEye;         // the sun in eye space, shading strength (0: flat)
    vec4 depth;          // the cells' depth bias (mesh_cells.vert): relative, additive; 1 for
                         // the draw behind the ground, else 0; -
} table;

layout(binding = 1) uniform sampler2D levels;

out gl_PerVertex { vec4 gl_Position; };

void main()
{
    vec4 texel = texelFetch(levels, ivec2(int(vertexId % 2048u), int(vertexId / 2048u)), 0);
    bool has = texel.w > 0.5;
    float d = has ? texel.x : 0.0;
    vec3 surface = position + table.upWorld.xyz * (d * table.upWorld.w);
    vec4 eye = table.viewFromAnchor * vec4(surface, 1.0);
    eyePosition = eye.xyz;
    vec4 clip = table.projection * eye;
    clip.z = clip.z * (1.0 + table.depth.x) + table.depth.y * clip.w;
    gl_Position = clip;
    noTable = has ? 0.0 : 1.0;
    cover = -d;
}
