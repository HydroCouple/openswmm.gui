#version 440

// 3D globe viewer (owner 2026-12-09): the subcatchments' prisms. A vertex is its position relative
// to the chunk's anchor and a packed word: the feature (22 bits), whether it moves up by the
// feature's lift (the cap and the walls' tops, bit 22), whether it is a wall's (bit 23), its corner
// in its triangle (2 bits: the fragment's barycentric coordinates, for the rims) and which of the
// triangle's edges are rims (3 bits, the same on the three vertices). The feature's up and lift
// are fetched here from a float texture (up.xyz, lift; 2,048 wide), its color per fragment.

layout(location = 0) in vec3 position;
layout(location = 1) in uint packed;

layout(location = 0) out vec3 eyePosition;
layout(location = 1) out vec3 barycentric;
layout(location = 2) flat out uint feature;
layout(location = 3) flat out uint edgeMask;

layout(std140, binding = 0) uniform Extrusion {
    mat4 viewFromAnchor; // eye space from the chunk's anchor frame
    mat4 projection;     // clip from eye space, with the backend's corrections
    vec4 viewport;       // device width, device height, device pixel ratio, orthographic (1)
    vec4 up;             // the zenith in eye space (a level cap's normal)
    vec4 light;          // the sun in eye space (xyz), shading strength
    vec4 edge;           // rim half width (device px), -, -, -
    vec4 edgeColor;      // straight RGBA: the kind's outline
    vec4 depth;          // relative bias, additive bias (orthographic), -, - (MeshPass's)
    vec4 exposure;       // the sun's brightness on the lit face (1 unlit), -, -, -
} extrusion;

layout(binding = 1) uniform sampler2D featureData;

out gl_PerVertex { vec4 gl_Position; };

void main()
{
    feature = packed & 0x3fffffu;
    vec3 p = position;
    if ((packed & 0x400000u) != 0u) {
        vec4 data = texelFetch(featureData, ivec2(int(feature % 2048u), int(feature / 2048u)), 0);
        p += data.xyz * data.w;
    }
    vec4 eye = extrusion.viewFromAnchor * vec4(p, 1.0);
    eyePosition = eye.xyz;
    vec4 clip = extrusion.projection * eye;
    clip.z = clip.z * (1.0 + extrusion.depth.x) + extrusion.depth.y * clip.w;
    gl_Position = clip;
    uint corner = (packed >> 24u) & 3u;
    barycentric = vec3(corner == 0u ? 1.0 : 0.0, corner == 1u ? 1.0 : 0.0, corner == 2u ? 1.0 : 0.0);
    edgeMask = (packed >> 26u) & 7u;
}
