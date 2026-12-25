#version 440

// 3D globe viewer P5.7c: the water surface. A vertex is a display triangle's corner at the bed,
// relative to the chunk's anchor, and its mesh vertex: the texel of the levels texture (RGBA32F,
// 2,048 wide) that holds the vertex's depth, its velocity east and north, and whether it has water
// (1) or none (0; the depth is then NaN, which this shader never reads). The corner rises from the
// bed along the chunk's up by the depth, scaled as the relief scales heights; a corner without
// water stays at the bed and marks its triangles dry (mesh_water.frag discards them).

layout(location = 0) in vec3 position;
layout(location = 1) in uint vertexId;

layout(location = 0) out vec3 eyePosition;
layout(location = 1) out vec2 planar;
layout(location = 2) out float depth;
layout(location = 3) out vec2 velocity;
layout(location = 4) out float noWater;

layout(std140, binding = 0) uniform Water {
    mat4 viewFromAnchor; // eye space from the chunk's anchor frame
    mat4 projection;     // clip from eye space, with the backend's corrections
    vec4 viewport;       // device width, device height, device pixel ratio, orthographic (1)
    vec4 upWorld;        // the chunk's up (world), world height per meter of depth
    vec4 eastWorld;      // the planar frame's east (world), meters per world unit
    vec4 northWorld;     // its north (world); unused
    vec4 planarOffset;   // the anchor's planar position (meters), waves, glint
    vec4 upEye;          // the chunk's up in eye space, clarity (meters)
    vec4 eastEye;        // east in eye space, shoreline width (meters of depth; 0: no foam)
    vec4 northEye;       // north in eye space, opacity
    vec4 sunEye;         // R30: the sun in eye space, shading strength (0: unlit)
    vec4 shallow;        // straight RGB
    vec4 deep;           // straight RGB
    vec4 waves[4];       // the four ripples' directions east, their directions north, their
                         // wavenumbers (rad/m), their steepnesses
    vec4 phases;         // per ripple: its phase on the clock (rad)
    vec4 flow;           // the flow map: the two phases' ages (s) and weights
    vec4 chop;           // the chop's drift (meters), cell (meters), slope per unit gradient
    vec4 edge;           // R37: minimum depth (meters), line width (device px), least opacity
    vec4 edgeColor;      // R37: the boundary line, straight RGB and alpha
    vec4 depth;          // the cells' depth bias (mesh_cells.vert): relative, additive, -, -
    vec4 exposure;       // R38: the sun's brightness on the lit body (1 unlit); the far
                         // glitter's twinkle clock (turns); the wind's heading (east, north)
    vec4 gust;           // the wind's gusts: drift (meters, wrapped), patch cell (meters), contrast
    vec4 flowRough;      // the current: roughness gain, speed of full gain (m/s); turbidity cell
                         // (meters), turbidity contrast
} water;

layout(binding = 1) uniform sampler2D levels;

out gl_PerVertex { vec4 gl_Position; };

void main()
{
    vec4 texel = texelFetch(levels, ivec2(int(vertexId % 2048u), int(vertexId / 2048u)), 0);
    bool wet = texel.w > 0.5;
    float d = wet ? texel.x : 0.0;
    vec3 surface = position + water.upWorld.xyz * (d * water.upWorld.w);
    vec4 eye = water.viewFromAnchor * vec4(surface, 1.0);
    eyePosition = eye.xyz;
    vec4 clip = water.projection * eye;
    clip.z = clip.z * (1.0 + water.depth.x) + water.depth.y * clip.w;
    gl_Position = clip;
    planar = water.planarOffset.xy +
             vec2(dot(position, water.eastWorld.xyz), dot(position, water.northWorld.xyz)) *
                 water.eastWorld.w;
    depth = d;
    velocity = wet ? texel.yz : vec2(0.0);
    noWater = wet ? 0.0 : 1.0;
}
