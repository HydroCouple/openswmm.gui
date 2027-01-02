#version 440

// Scalability S2: the 2D mesh on the ground by a per-pixel cell locator (meshlocator.h), the rules
// of mesh_cells_decal.frag and mesh_field.frag drawn another way. The fragment is a face of a
// leaf's box turned away from the eye (mesh_locate.vert). The ground under its pixel is read back
// from the terrain's depth (binding 9), taken through the projection and the view into the
// locator's anchor frame, then into the leaf's frame (scene x, y about the leaf's center, height
// about its mid height). Inside the leaf's box and height band, the point's bin names the
// candidate triangles; the first that contains the point (barycentric coordinates, in float about
// the triangle's first vertex) is the cell's. The cell then draws as at the bed, in one pass: its
// color; the fields of this draw over it (up to two, locate.stage.y; mesh_field.frag's rules, the
// value's change per pixel from the triangle's own gradients); its edges (the barycentric distance
// in device pixels; a quad's diagonal is no edge; fading as the cells shrink; the nearest edge's
// own stroke when the colors carry one per edge, locate.edge.w); the selection's fill and
// outline; the selected edges' stroke (locate.exposure.z). The sun lights the ground's own slope.
// The ground's depth goes back by the drape margin under the cells. With more than two field
// layers, later draws (locate.stage.x 0) add their fields and the last draws the edges and the
// selection (locate.stage.z).
// Slice D (table locality): everything the search reads is the leaf's own and contiguous. The
// leaf's texels 9 and 10 give its first record, first vertex entry and first edge table entry
// (16 bits a float). A candidate is a leaf-local record index; a record names its vertices and
// edges by leaf-local 16-bit ids into the leaf's vertex entries and its edge table (leafTables,
// which also holds each record's topology triangle for the fields' textures). Edge ids are read
// only when a stroke or the selection needs them.
// S3 (2026-12-12, values on the GPU): a field layer may read the results' values instead of
// per-triangle arrays (its Field block's mode.w): VertexDepth (1) the depth at the triangle's
// three vertices (leafTables' third section maps the record's leaf-local vertices to vertex ids;
// the depths are the layer's slot 12, the cells' words its slot 13), drawn where the cell is
// shown and a corner is above the cutoff; CellDepth (2) the cell's depth at every corner (its
// slot 12), drawn where it is above the cutoff. A cell's word (R32F bits): the sign bit set
// where the cell is hidden, the magnitude its depth or +infinity for none; read as bits, never
// through isnan (Metal's fast math may fold it). A Colors layer of either shades each corner
// from the block's ramp table (1,024 premultiplied colors over the sampler's range, linearly
// filtered) and mixes them as the corner colors. locate.stage.w says the values are up.
// S4 (2026-12-12, the mesh at its bed): the depth read is the bed's own (mesh_bed.vert drew the
// leaves' triangles from the tables) with the terrain or the plane around and through it. In bed
// mode (locate.grid.w) the point must lie on the found triangle's own bed plane (its corners'
// displayed heights, leafTables' fourth section from the leaf's firstHeight, texel 11; a
// millimeter, a 1e-5 share of the eye distance and four steps of the stored depth to spare: in a
// Plan view the depth range runs to the horizon, so a step is centimeters there and the bed's own
// depth, rounded, lands up to about three steps off its plane): a terrain poking through a cell, or
// the plane under a raised cell's neighbor, is left alone, as the depth test leaves it where the
// triangles stand by themselves. The derivatives then come from the triangle's own bed plane (the
// neighbor pixels' rays meet it where this pixel's would move), not from the neighbors' depth: at
// the bed's rims a neighbor lies on the plane, the skirt or a terrain poking through, and its
// depth would skew the edge widths and the lit normal there. The leaf comes from
// mesh_locate.vert (S4b: from the drawn leaves' list). S4c: where the leaf's bed was drawn by its
// far grid (mesh_bed_far.vert) the depth lies up to the leaf's tolerance under the bed (the grid
// lies under it everywhere; a neighbor's grid or true triangles that win the depth lie between),
// so the bed-plane test lets that much more through there; the cell found is then at most half a
// pixel from the true one, the rule the far grid is drawn by.
// Seams (owner 2026-12-12): at the bed, a corner another leaf shares (a leaf-local entry under the
// leaf's seam count, texel 13) stands at its one place (mesh_bed.vert), the seam point; here it is
// carried into the leaf's frame, its x, y and its height there, so the triangle searched is the
// one drawn and two leaves split their seam as their triangles do. The search runs about the leaf's
// center (the entries less the box's center, exact), where the frame's floats are fine. The box
// reaches the leaf's seam slack further across, its bins likewise (the builder).
// Rim walls (G-D2b R, 2026-12-16): at the bed the near leaves also draw their rim walls
// (mesh_bed.vert), in place of the old skirt. In the forward and visibility variants a wall's
// pixel (the record's or the id's bit 31) is painted by paintWall: kept where the frame's depth
// lies on the wall's plane, shaded by the old skirt's rule, pushed back as the cells are.

#ifdef LOCATE_FORWARD
// Bed fix B-F (2026-12-15; mesh_locate_forward.frag.qsb): at the bed, a near leaf's triangles
// drawn a second time (mesh_bed.vert's LOCATE_FORWARD) after the depth copy; each pixel is its
// own triangle's, kept where the point the frame's depth shows lies on that triangle's plane by
// the box's bed test (a millimeter, 1e-5 of the distance and four steps of the stored depth,
// along the leaf's height axis), and shades as below with no search, the barycentrics and their
// change per pixel from the rasterizer.
layout(location = 0) in vec3 eyePosition;
layout(location = 1) in vec3 barycentric;
layout(location = 2) flat in int leafIndex;
layout(location = 3) flat in uint recordIndex;
#elif defined(LOCATE_VISIBILITY)
// Lever B (2026-12-16; mesh_locate_visible.frag.qsb): at the bed, one full-screen triangle
// (depth_copy.vert) after the depth copy instead of the near leaves' triangles a second time.
// Each pixel's triangle comes from MeshPass's own target (binding 19: leaf * kLeafTriangles +
// slot + 1, 0 none), drawn before the frame's main pass, whose depth the main pass wrote into
// the frame's. It then shades as a box's pixel does with its found triangle: no search; the bed
// test (which keeps the pixel, as it keeps a forward triangle's: a far grid's depth a hair
// nearer at the seam still lies on the triangle's plane) and the bed plane's derivatives as
// theirs. No input.
#else
layout(location = 0) in vec3 eyePosition;
layout(location = 1) flat in vec3 faceNormal;
layout(location = 2) flat in int leafIndex;
layout(location = 3) flat in float farTolerance; // S4c
layout(location = 4) flat in uint gridOnly;       // B-F: a near leaf beside its triangles
#endif

layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform Locate {
    mat4 viewFromAnchor;
    mat4 projection;
    mat4 anchorFromEye;
    mat4 eyeFromClip;
    vec4 viewport;      // device width, device height, device pixel ratio, orthographic (1)
    vec4 up;            // the zenith in eye space
    vec4 light;         // the sun in eye space (xyz), shading strength (0: unlit)
    vec4 edge;          // edge half width, selection outline half width, fade size (device px), strokes per edge (1)
    vec4 edgeColor;     // straight RGBA
    vec4 selectionFill; // straight RGBA, over a selected cell
    vec4 selectionEdge; // straight RGBA, along a selected cell's edges
    vec4 exposure;      // the sun's brightness on the lit face (1 unlit), -, selected edge stroke half width (0 none), the walls are ground (1; rim walls)
    vec4 decal;         // S4: the bed depth's relative and additive bias (mesh_bed.vert), 1 when clip depth runs 0 to 1, 1 when the rows run against clip y
    vec4 drape;         // the ground's push-back: meters, a share of the distance, ortho per meter
    vec4 grid;          // bins along a leaf's edge, texels per leaf, - (S4b), bed mode (S4)
    vec4 stage;         // draw the cells (1), field layers in this draw (0..2), draw the edges and the selection (1), the values are up (1; S3)
    // Owner 2026-12-12 (MeshPass putRing): the boundary conditions' ring and the coupled cells;
    // the vertex stages' Locate stops before it.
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
} locate;

// 4K quads fps (2026-12-15): the ground variant (mesh_locate_ground.frag.qsb, LOCATE_GROUND)
// never draws at the bed, so the bed mode's code (locate.grid.w: the depth's bias, the seams, the
// bed-plane test) is left out of it as text, its registers with it.

// mesh_field.frag's Field block, for each of the draw's two field layers.
layout(std140, binding = 16) uniform FieldA {
    vec4 mode;   // kind (0 colors, 1 bands, 2 isolines), level count, with values (1), source (0 corners, 1 vertex depths, 2 cell depths)
    vec4 limits; // cutoff, lower limit, upper limit, -
    vec4 below;  // Colors with values: under the lower limit
    vec4 levels[256]; // the level, its half width (logical px)
    vec4 colors[256]; // Bands: per band; Isolines: [0]
    vec4 range;       // S3: the ramp's low, high, log floor (0: linear), -
    vec4 above;       // S3: the ramp's above color over high, premultiplied (a 0: none)
    uvec4 ramp[256];  // S3: the ramp, four packed premultiplied RGBA8 colors a texel (red low)
} fieldA;

layout(std140, binding = 17) uniform FieldB {
    vec4 mode;
    vec4 limits;
    vec4 below;
    vec4 levels[256];
    vec4 colors[256];
    vec4 range;
    vec4 above;
    uvec4 ramp[256];
} fieldB;

layout(binding = 1) uniform sampler2D cellColors;  // one RGBA8 per cell, 2,048 wide
layout(binding = 2) uniform sampler2D cellFlags;   // one R8 per cell: 1 selected
layout(binding = 3) uniform sampler2D vertices;    // RGBA32F: two leaf vertex entries' scene x, y (origin-relative)
layout(binding = 4) uniform usampler2D triangles;  // RGBA32UI, one per record: v0|v1<<16, v2|e0<<16, e1|e2<<16, cell|mask<<24
#ifndef LOCATE_VISIBILITY
// Windows readiness (2026-12-16): the search tables; the visibility branch never searches, and
// without them its HLSL keeps to Direct3D 11's 16 sampler slots.
layout(binding = 5) uniform usampler2D bins;       // RG32UI per bin: offset, count
#endif
layout(binding = 6) uniform sampler2D leaves;      // RGBA32F, 16 per leaf (mesh_locate.vert)
#ifndef LOCATE_VISIBILITY
layout(binding = 7) uniform usampler2D candidates; // R32UI: two 16-bit leaf-local record indices
#endif
layout(binding = 8) uniform sampler2D edgeColors;  // C6b: one straight RGBA per edge, 2,048 wide
layout(binding = 9) uniform sampler2D terrainDepth;
layout(binding = 10) uniform sampler2D edgeWidths; // C6b: one width (logical px) per edge
layout(binding = 11) uniform sampler2D edgeFlags;  // 1 where the edge is selected
layout(binding = 12) uniform sampler2D fieldValuesA; // RGBA32F per triangle: its corners, w 1 if set, 2,048 wide; S3: the vertex depths (VertexDepth) or the cells' words (CellDepth), R32F
layout(binding = 13) uniform sampler2D fieldColorsA; // RGBA8, three per triangle (Colors), 4,096 wide; S3: the cells' words (VertexDepth)
layout(binding = 14) uniform sampler2D fieldValuesB;
layout(binding = 15) uniform sampler2D fieldColorsB;
layout(binding = 18) uniform usampler2D leafTables; // R32UI: each record's topology triangle, then the leaves' edge tables
#ifdef LOCATE_VISIBILITY
layout(binding = 19) uniform usampler2D visibleIds; // Lever B: R32UI, MeshPass's own target
#endif

const uint kNone = 0xffffffffu;
const uint kNoLocalEdge = 0xffffu;
const float kInsideEps = 1.0e-5;

vec4 leafTexel(int leaf, int k)
{
    int i = leaf * int(locate.grid.y) + k;
    return texelFetch(leaves, ivec2(i % 4096, i / 4096), 0);
}

ivec2 wide(uint index)
{
    return ivec2(int(index % 4096u), int(index / 4096u));
}

ivec2 narrow(uint index)
{
    return ivec2(int(index % 2048u), int(index / 2048u));
}

// Two vertex entries per RGBA32F texel: the even one in xy, the odd one in zw.
vec2 vertexAt(uint entry)
{
    vec4 pair = texelFetch(vertices, wide(entry >> 1u), 0);
    return (entry & 1u) == 0u ? pair.xy : pair.zw;
}

#ifndef LOCATE_VISIBILITY
// Two leaf-local candidates per R32UI texel: the even one in the low half.
uint candidateAt(uint index)
{
    uint pair = texelFetch(candidates, wide(index >> 1u), 0).r;
    return (index & 1u) == 0u ? (pair & 0xffffu) : (pair >> 16u);
}
#endif

// The wireframe edge index of a record's leaf-local edge, kNone for none (a quad's diagonal).
uint edgeIdAt(uint firstEdge, uint local)
{
    return local == kNoLocalEdge ? kNone : texelFetch(leafTables, wide(firstEdge + local), 0).r;
}

// A float carrying 16 bits, two to an offset (mesh_locate's leaf texels 9 and 10).
uint offsetOf(vec2 halves)
{
    return uint(halves.x) | (uint(halves.y) << 16u);
}

// Premultiplied top over premultiplied under.
vec4 over(vec4 top, vec4 under)
{
    return top + under * (1.0 - top.a);
}

// A straight color at coverage c, premultiplied.
vec4 premultiplied(vec4 straight, float c)
{
    float a = straight.a * c;
    return vec4(straight.rgb * a, a);
}

// Owner 2026-12-12: an edge's flags (bit 0 selected, bits 1-3 its ring code); 0 for none.
uint edgeFlagOf(uint id)
{
    return id == kNone ? 0u : uint(texelFetch(edgeFlags, narrow(id), 0).r * 255.0 + 0.5);
}

bool edgeSelected(uint id)
{
    return (edgeFlagOf(id) & 1u) != 0u;
}

// S3: a NaN by its bits (fast math may fold isnan): an exponent of ones and a mantissa.
bool nanBits(float x)
{
    return (floatBitsToUint(x) & 0x7fffffffu) > 0x7f800000u;
}

// S3: one of the ramp's 1,024 colors, premultiplied.
vec4 rampTexel(int which, int i)
{
    uvec4 four = which == 0 ? fieldA.ramp[i >> 2] : fieldB.ramp[i >> 2];
    uint w = four[i & 3];
    return vec4(float(w & 0xffu), float((w >> 8u) & 0xffu), float((w >> 16u) & 0xffu),
                float(w >> 24u)) / 255.0;
}

// S3: the ramp's color at depth d (fieldRampColor's rule): the above color over high when there
// is one; else the table at d's position (the sampler's: linear, or logarithmic from the log
// floor) clamped to [0, 1], linearly filtered between its two neighbors.
vec4 rampColor(int which, float d)
{
    vec4 range = which == 0 ? fieldA.range : fieldB.range;
    vec4 above = which == 0 ? fieldA.above : fieldB.above;
    if (d > range.y && above.a > 0.0)
        return above;
    float f;
    if (range.z > 0.0)
        f = d > 0.0 ? log(d / range.z) / log(range.y / range.z) : -1.0;
    else
        f = range.y > range.x ? (d - range.x) / (range.y - range.x) : 0.0;
    f = clamp(f, 0.0, 1.0);
    float x = f * 1023.0;
    int i0 = int(floor(x));
    int i1 = min(i0 + 1, 1023);
    return mix(rampTexel(which, i0), rampTexel(which, i1), x - float(i0));
}

// S3: the values texture of layer `which` at `index` (its slot 12), one float.
float valueAt(int which, uint index)
{
    return which == 0 ? texelFetch(fieldValuesA, narrow(index), 0).r
                      : texelFetch(fieldValuesB, narrow(index), 0).r;
}

// mesh_field.frag's display of field layer `which` (0 A, 1 B) of this draw over the cell at
// `tri`: premultiplied, alpha 0 where it draws nothing. `grad` maps a corner's weight to its
// change per device pixel across and down the screen (the triangle's barycentric gradients along
// the ground point's change), `lit` the sun's factor on the ground. S3: `cell` and `vertexIds`
// (the record's three topology vertices) for a layer read from the values.
vec4 fieldColor(int which, uint tri, uint cell, uvec3 vertexIds, vec3 bary, mat3x2 grad,
                float lit)
{
    vec4 mode = which == 0 ? fieldA.mode : fieldB.mode;
    vec4 limits = which == 0 ? fieldA.limits : fieldB.limits;
    int kind = int(mode.x + 0.5);
    int count = int(mode.y + 0.5);
    int source = int(mode.w + 0.5);
    vec4 corners;
    if (source == 0) {
        corners = which == 0 ? texelFetch(fieldValuesA, narrow(tri), 0)
                             : texelFetch(fieldValuesB, narrow(tri), 0);
    } else {
        if (locate.stage.w < 0.5)
            return vec4(0.0); // no step is whole yet
        // The cell's word: hidden in the sign bit, the depth (or +infinity: none) in the rest.
        uint word = floatBitsToUint(
            source == 1 ? (which == 0 ? texelFetch(fieldColorsA, narrow(cell), 0).r
                                      : texelFetch(fieldColorsB, narrow(cell), 0).r)
                        : valueAt(which, cell));
        if (source == 1) {
            if ((word & 0x80000000u) != 0u)
                return vec4(0.0); // hidden
            vec3 d = vec3(valueAt(which, vertexIds.x), valueAt(which, vertexIds.y),
                          valueAt(which, vertexIds.z));
            if (nanBits(d.x) || nanBits(d.y) || nanBits(d.z) ||
                max(d.x, max(d.y, d.z)) <= limits.x)
                return vec4(0.0);
            corners = vec4(d, 1.0);
        } else {
            uint magnitude = word & 0x7fffffffu;
            if (magnitude >= 0x7f800000u)
                return vec4(0.0); // no depth
            float d = uintBitsToFloat(magnitude);
            if (d <= limits.x)
                return vec4(0.0);
            corners = vec4(d, d, d, 1.0);
        }
    }
    float value = dot(bary, corners.xyz);
    if (kind == 0) {
        if (mode.z > 0.5) {
            if (corners.w < 0.5 || value <= limits.x)
                return vec4(0.0);
            if (value < limits.y) {
                vec4 below = which == 0 ? fieldA.below : fieldB.below;
                return below.a <= 0.0 ? vec4(0.0) : vec4(below.rgb * lit, below.a);
            }
        }
        vec4 color;
        if (source == 0) {
            uint first = tri * 3u;
            color = which == 0 ? bary.x * texelFetch(fieldColorsA, wide(first), 0) +
                                     bary.y * texelFetch(fieldColorsA, wide(first + 1u), 0) +
                                     bary.z * texelFetch(fieldColorsA, wide(first + 2u), 0)
                               : bary.x * texelFetch(fieldColorsB, wide(first), 0) +
                                     bary.y * texelFetch(fieldColorsB, wide(first + 1u), 0) +
                                     bary.z * texelFetch(fieldColorsB, wide(first + 2u), 0);
        } else {
            // S3: the corners' colors from the ramp, mixed as the corner colors are.
            color = bary.x * rampColor(which, corners.x) + bary.y * rampColor(which, corners.y) +
                    bary.z * rampColor(which, corners.z);
        }
        return color.a <= 0.0 ? vec4(0.0) : vec4(color.rgb * lit, color.a);
    }
    if (corners.w < 0.5)
        return vec4(0.0);
    if (kind == 2) {
        // The value's change per device pixel: its gradient over the triangle along the screen.
        vec2 change = grad * corners.xyz;
        float perPixel = max(length(change), 1e-20);
        float coverage = 0.0;
        for (int i = 0; i < 256; ++i) {
            if (i >= count)
                break;
            vec4 level = which == 0 ? fieldA.levels[i] : fieldB.levels[i];
            float distancePx = abs(value - level.x) / perPixel;
            float halfWidth = level.y * locate.viewport.z;
            coverage = max(coverage, clamp(halfWidth + 0.5 - distancePx, 0.0, 1.0));
        }
        if (coverage <= 0.0)
            return vec4(0.0);
        return (which == 0 ? fieldA.colors[0] : fieldB.colors[0]) * coverage;
    }
    if (value < limits.y || value <= limits.x || value > limits.z)
        return vec4(0.0);
    int band = 0;
    for (int i = 0; i < 255; ++i) {
        if (i >= count)
            break;
        float level = which == 0 ? fieldA.levels[i].x : fieldB.levels[i].x;
        if (level <= value)
            band = i + 1;
    }
    vec4 color = which == 0 ? fieldA.colors[band] : fieldB.colors[band];
    return vec4(color.rgb * lit, color.a);
}

// Seams: a leaf-local entry about the leaf's center: under the seam count (seams.z) its seam point
// in the leaf's frame (anchor, rows r0..r2), its height about the mid height in z; else its own
// x, y less the box's center (z unused).
vec3 cornerAt(uint firstVertex, uint local, vec4 seams, vec2 center, vec3 anchor, vec3 r0, vec3 r1,
              vec3 r2)
{
#ifndef LOCATE_GROUND
    if (float(local) < seams.z) {
        vec3 w = texelFetch(vertices, wide(offsetOf(seams.xy) + local), 0).xyz - anchor;
        return vec3(dot(r0, w), dot(r1, w), dot(r2, w));
    }
#endif
    return vec3(vertexAt(firstVertex + local) - center, 0.0);
}

// A point of eye space in the leaf's frame (anchor, rows r0..r2: mesh_locate.frag's main).
vec3 toLeaf(vec3 eye, vec3 anchor, vec3 r0, vec3 r1, vec3 r2)
{
    vec3 w = (locate.anchorFromEye * vec4(eye, 1.0)).xyz - anchor;
    return vec3(dot(r0, w), dot(r1, w), dot(r2, w));
}

// The ground's depth pushed back from the eye by the drape margin under the cells (the decal's
// rule): main's, and a rim wall's.
float pushedBack(float groundDepth, vec3 eyeAt)
{
    float range2 = length(eyeAt);
    float margin = locate.drape.x + locate.drape.y * range2;
    return locate.drape.z > 0.0 ? groundDepth - margin * locate.drape.z
                                : groundDepth * range2 / (range2 + margin);
}

#if defined(LOCATE_FORWARD) || defined(LOCATE_VISIBILITY)
// Rim walls (G-D2b R, 2026-12-16): wall j of the leaf (texel 14: its walls' first word, two a
// wall: the ends a | b << 16, seam entries, then the cell; texel 15: their feet's first texel, two
// a wall, the fourth float its bed side), kept where the point the frame's depth shows (shown;
// stepped, four steps of the stored depth further) lies on one of its triangles' planes (the
// tops are the bed's stored places, the feet exact: the quad is twisted by millimeters; a wall
// whose bed crosses the base height has mesh_bed.vert's other pair) by the
// bed test's tolerance (a millimeter, 1e-5 of the distance and the steps, along the plane's
// normal, in the anchor frame's meters), painted by the old skirt's rule (mesh_cells.frag on a
// skirt triangle: every edge masked, so no stroke; the cell's color lit on the face, then the
// coupled and selected fills) and pushed back as the cells are. Under the mesh-bed Ground the
// walls are ground (locate.exposure.w): the ground decal paints them, as it painted the skirt.
// The forward paint (no depth test) leaves a wall's inner face, seen from its bed's side above
// both its tops, to the bed that hides it there (else both paint the depth band at the rim).
void paintWall(int leaf, uint j, vec3 shown, vec3 stepped, float groundDepth, bool orthographic)
{
    uint word = offsetOf(leafTexel(leaf, 14).xy) + 2u * j;
    uint ends = texelFetch(leafTables, wide(word), 0).r;
    uint cell = texelFetch(leafTables, wide(word + 1u), 0).r;
    uint seam = offsetOf(leafTexel(leaf, 13).xy);
    uint foot = offsetOf(leafTexel(leaf, 15).xy) + 2u * j;
    vec3 topA = texelFetch(vertices, wide(seam + (ends & 0xffffu)), 0).xyz;
    vec3 topB = texelFetch(vertices, wide(seam + (ends >> 16u)), 0).xyz;
    vec4 footAndSide = texelFetch(vertices, wide(foot), 0);
    vec3 footA = footAndSide.xyz;
    vec3 footB = texelFetch(vertices, wide(foot + 1u), 0).xyz;
    vec3 at = (locate.anchorFromEye * vec4(shown, 1.0)).xyz;
    vec3 further = (locate.anchorFromEye * vec4(stepped, 1.0)).xyz;
    float reach = 0.001 + 1.0e-5 * length(shown);
    // Its triangles as mesh_bed.vert draws them: top a, top b, foot b; top a, foot b, foot a;
    // crossing the base height, top a, the crossing, foot a (top a, top b, foot a's plane) and
    // the crossing, top b, foot b (the first's).
    vec3 upper = cross(topB - topA, footB - topA);
    vec3 lower = cross(footB - topA, footA - topA);
    vec3 crossed = cross(topB - topA, footA - topA);
    bool onUpper = length(upper) > 0.0 &&
                   abs(dot(upper, at - topA)) <= reach * length(upper) + abs(dot(upper, further - at));
    bool onLower = length(lower) > 0.0 &&
                   abs(dot(lower, at - topA)) <= reach * length(lower) + abs(dot(lower, further - at));
    bool onCrossed =
        length(crossed) > 0.0 &&
        abs(dot(crossed, at - topA)) <= reach * length(crossed) + abs(dot(crossed, further - at));
    if (locate.exposure.w > 0.5 || !(groundDepth > 0.0) || !(onUpper || onLower || onCrossed))
        discard;
    vec3 n = onUpper ? upper : (onLower ? lower : crossed);
#ifdef LOCATE_FORWARD
    vec3 towardEye = orthographic ? mat3(locate.anchorFromEye) * vec3(0.0, 0.0, 1.0)
                              : (locate.anchorFromEye * vec4(0.0, 0.0, 0.0, 1.0)).xyz - topA;
    vec3 rise = (topA + topB) - (footA + footB);
    vec3 bedSide = footAndSide.w * cross(topB - topA, -rise);
    bool aboveTops = dot(rise, towardEye) > 0.0 &&
                     (orthographic || dot(rise, towardEye + topA - topB) > 0.0);
    if (dot(bedSide, towardEye) > 0.0 && aboveTops)
        discard;
#endif
    ivec2 texel = narrow(cell);
    vec4 color = locate.stage.x > 0.5 ? texelFetch(cellColors, texel, 0) : vec4(0.0);
    uint cellFlag = uint(texelFetch(cellFlags, texel, 0).r * 255.0 + 0.5);
    bool rest = locate.stage.z > 0.5;
    vec3 normal = normalize(mat3(locate.viewFromAnchor) * n);
    vec3 toEye = orthographic ? vec3(0.0, 0.0, 1.0) : normalize(-shown);
    if (dot(normal, toEye) < 0.0)
        normal = -normal;
    float s = locate.light.w;
    float lit = ((1.0 - s) + s * max(dot(normal, locate.light.xyz), 0.0)) /
                max((1.0 - s) + s * max(dot(locate.up.xyz, locate.light.xyz), 0.0), 1e-3);
    lit *= locate.exposure.x;
    color = vec4(color.rgb * lit * color.a, color.a); // premultiplied from here on
    if (rest && (cellFlag & 2u) != 0u)
        color = over(premultiplied(locate.coupledFill, 1.0), color);
    if (rest && (cellFlag & 1u) != 0u)
        color = over(premultiplied(locate.selectionFill, 1.0), color);
    fragColor = color.a > 0.0 ? color : vec4(0.0);
    gl_FragDepth = pushedBack(groundDepth, shown);
}
#endif

// S4 (bed mode): where the ray through the device pixel at gl_FragCoord.xy + offset meets the
// found triangle's bed plane (through point, normal n, in the leaf's frame), in that frame and
// (eyePoint) in eye space; z is this pixel's clip depth, ok false where the ray runs along the
// plane.
vec3 bedNeighbor(vec2 offset, float z, bool orthographic, vec3 anchor, vec3 r0, vec3 r1, vec3 r2,
                 vec3 n, vec3 point, out vec3 eyePoint, out bool ok)
{
    vec2 ndcN = (gl_FragCoord.xy + offset) / locate.viewport.xy * 2.0 - 1.0;
    if (locate.decal.w > 0.5)
        ndcN.y = -ndcN.y;
    vec4 h = locate.eyeFromClip * vec4(ndcN, z, 1.0);
    vec3 eyeN = h.xyz / h.w;
    vec3 eyeDir = orthographic ? vec3(0.0, 0.0, -1.0) : eyeN;
    vec3 origin = toLeaf(eyeN, anchor, r0, r1, r2);
    vec3 dir = toLeaf(eyeN + eyeDir, anchor, r0, r1, r2) - origin;
    float denominator = dot(n, dir);
    ok = abs(denominator) > 1.0e-12;
    float t = ok ? dot(n, point - origin) / denominator : 0.0;
    eyePoint = eyeN + t * eyeDir;
    return origin + t * dir;
}

void main()
{
#ifdef LOCATE_FORWARD
    bool orthographic = locate.viewport.w > 0.5;
    vec3 eyeAt = eyePosition;
    // Before any discard: the derivatives need the whole quad.
    vec3 slopeX = dFdx(eyePosition);
    vec3 slopeY = dFdy(eyePosition);
    vec3 baryX = dFdx(barycentric);
    vec3 baryY = dFdy(barycentric);
    // The point the frame's depth shows here (the locator's unprojection, the bias taken back),
    // kept where it lies on this triangle's plane by the locator's bed test: a millimeter, 1e-5
    // of the distance and four steps of the stored depth, in the leaf's heights (its frame's
    // height column, texel 3, in eye space: the plane's rise per meter of height there).
    float groundDepth = texelFetch(terrainDepth, ivec2(gl_FragCoord.xy), 0).r;
    vec2 ndc = gl_FragCoord.xy / locate.viewport.xy * 2.0 - 1.0;
    if (locate.decal.w > 0.5)
        ndc.y = -ndc.y;
    float z = locate.decal.z > 0.5 ? groundDepth : groundDepth * 2.0 - 1.0;
    z = (z - locate.decal.y) / (1.0 + locate.decal.x);
    vec4 shownH = locate.eyeFromClip * vec4(ndc, z, 1.0);
    vec3 shown = shownH.xyz / shownH.w;
    float zSteps = groundDepth + 4.0 * exp2(floor(log2(groundDepth)) - 23.0);
    zSteps = locate.decal.z > 0.5 ? zSteps : zSteps * 2.0 - 1.0;
    zSteps = (zSteps - locate.decal.y) / (1.0 + locate.decal.x);
    vec4 stepsH = locate.eyeFromClip * vec4(ndc, zSteps, 1.0);
    if ((recordIndex & 0x80000000u) != 0u) { // rim walls
        paintWall(leafIndex, recordIndex & 0xfffu, shown, stepsH.xyz / stepsH.w, groundDepth,
                  orthographic);
        return;
    }
    vec3 plane = cross(slopeX, slopeY);
    vec3 heightAxis = mat3(locate.viewFromAnchor) * leafTexel(leafIndex, 3).xyz;
    float rise = dot(plane, heightAxis);
    float vertical = max(abs(rise), 1.0e-6 * length(plane) * length(heightAxis));
    float signedOff = dot(plane, shown - eyeAt) / (rise < 0.0 ? -vertical : vertical);
    float steps = abs(dot(plane, stepsH.xyz / stepsH.w - shown)) / vertical;
    if (!(groundDepth > 0.0) || abs(signedOff) > 0.001 + 1.0e-5 * length(eyeAt) + steps)
        discard;
    int leaf = leafIndex;
    uint found = recordIndex;
    uvec4 record = texelFetch(triangles, wide(found), 0);
    vec3 bary = barycentric;
    uint firstEdge = offsetOf(leafTexel(leaf, 10).xy);
#else
#ifdef LOCATE_VISIBILITY
    bool orthographic = locate.viewport.w > 0.5;
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    float groundDepth = texelFetch(terrainDepth, pixel, 0).r;
    vec2 ndc = gl_FragCoord.xy / locate.viewport.xy * 2.0 - 1.0;
    if (locate.decal.w > 0.5)
        ndc.y = -ndc.y;
    float z = locate.decal.z > 0.5 ? groundDepth : groundDepth * 2.0 - 1.0;
    z = (z - locate.decal.y) / (1.0 + locate.decal.x); // the bed's bias taken back
    vec4 eyeH = locate.eyeFromClip * vec4(ndc, z, 1.0);
    vec3 eyeAt = eyeH.xyz / eyeH.w;
    // Before any discard: the derivatives need the whole quad (the bed plane's replace them).
    vec3 slopeX = dFdx(eyeAt);
    vec3 slopeY = dFdy(eyeAt);
    uint id = texelFetch(visibleIds, pixel, 0).r;
    if (id == 0u || !(groundDepth > 0.0))
        discard;
    if ((id & 0x80000000u) != 0u) { // rim walls: 0x80000000 | leaf << 12 | wall
        float zSteps = groundDepth + 4.0 * exp2(floor(log2(groundDepth)) - 23.0);
        zSteps = locate.decal.z > 0.5 ? zSteps : zSteps * 2.0 - 1.0;
        zSteps = (zSteps - locate.decal.y) / (1.0 + locate.decal.x);
        vec4 stepsH = locate.eyeFromClip * vec4(ndc, zSteps, 1.0);
        paintWall(int((id >> 12u) & 0x7ffffu), id & 0xfffu, eyeAt, stepsH.xyz / stepsH.w,
                  groundDepth, orthographic);
        return;
    }
    int leaf = int((id - 1u) >> 10u); // MeshLocatorSnapshot::kLeafTriangles a leaf
    vec4 anchorBin = leafTexel(leaf, 0);
    vec3 r0 = leafTexel(leaf, 4).xyz;
    vec3 r1 = leafTexel(leaf, 5).xyz;
    vec3 r2 = leafTexel(leaf, 6).xyz;
    vec4 box = leafTexel(leaf, 7);
    vec4 offsets = leafTexel(leaf, 9);
    uint firstVertex = offsetOf(offsets.zw);
    uint firstEdge = offsetOf(leafTexel(leaf, 10).xy);
    uint found = offsetOf(offsets.xy) + ((id - 1u) & 1023u);
    uvec4 record = texelFetch(triangles, wide(found), 0);
    vec3 local = toLeaf(eyeAt, anchorBin.xyz, r0, r1, r2);
    mat3 toAnchor = mat3(locate.anchorFromEye);
    vec2 dxdx = vec2(dot(r0, toAnchor * slopeX), dot(r1, toAnchor * slopeX));
    vec2 dxdy = vec2(dot(r0, toAnchor * slopeY), dot(r1, toAnchor * slopeY));
    vec4 seams = leafTexel(leaf, 13);
    vec3 c0 = cornerAt(firstVertex, record.x & 0xffffu, seams, box.xy, anchorBin.xyz, r0, r1, r2);
    vec3 c1 = cornerAt(firstVertex, record.x >> 16u, seams, box.xy, anchorBin.xyz, r0, r1, r2);
    vec3 c2 = cornerAt(firstVertex, record.y & 0xffffu, seams, box.xy, anchorBin.xyz, r0, r1, r2);
    vec2 e1 = c1.xy - c0.xy;
    vec2 e2 = c2.xy - c0.xy;
    vec2 q = local.xy - c0.xy;
    float det = e1.x * e2.y - e1.y * e2.x;
    if (abs(det) < 1e-30)
        discard;
    float l1 = (q.x * e2.y - q.y * e2.x) / det;
    float l2 = (e1.x * q.y - e1.y * q.x) / det;
    vec3 bary = vec3(1.0 - l1 - l2, l1, l2);
    const float farTolerance = 0.0; // the triangle's own depth, never a far grid's
    const uint gridOnly = 0u;
#else
    bool orthographic = locate.viewport.w > 0.5;
    bool front = (orthographic ? faceNormal.z : -dot(faceNormal, eyePosition)) > 0.0;
    // The ground under this pixel, back through the projection and the view.
    float groundDepth = texelFetch(terrainDepth, ivec2(gl_FragCoord.xy), 0).r;
    vec2 ndc = gl_FragCoord.xy / locate.viewport.xy * 2.0 - 1.0;
    if (locate.decal.w > 0.5)
        ndc.y = -ndc.y;
    float z = locate.decal.z > 0.5 ? groundDepth : groundDepth * 2.0 - 1.0;
    // S4 (bed mode): the bed's depth was pushed toward the eye by the triangles' bias
    // (mesh_bed.vert); taken back here, a bed pixel lands on its plane exactly, a terrain or plane
    // pixel that stood a hair above it (and lost there) a hair under it.
#ifndef LOCATE_GROUND
    if (locate.grid.w > 0.5)
        z = (z - locate.decal.y) / (1.0 + locate.decal.x);
#endif
    vec4 eyeH = locate.eyeFromClip * vec4(ndc, z, 1.0);
    vec3 eyeAt = eyeH.xyz / eyeH.w;
    vec3 world = (locate.anchorFromEye * vec4(eyeAt, 1.0)).xyz;
    // Into the leaf's frame.
    int leaf = leafIndex;
    vec4 anchorBin = leafTexel(leaf, 0);
    vec3 r0 = leafTexel(leaf, 4).xyz;
    vec3 r1 = leafTexel(leaf, 5).xyz;
    vec3 r2 = leafTexel(leaf, 6).xyz;
    vec4 box = leafTexel(leaf, 7);
    vec4 heights = leafTexel(leaf, 8);
    vec4 offsets = leafTexel(leaf, 9);
    uint firstTriangle = offsetOf(offsets.xy);
    uint firstVertex = offsetOf(offsets.zw);
    uint firstEdge = offsetOf(leafTexel(leaf, 10).xy);
    vec3 p = world - anchorBin.xyz;
    vec3 local = vec3(dot(r0, p), dot(r1, p), dot(r2, p));
    vec2 xy = box.xy + local.xy;
    // Before any discard: the derivatives need the whole quad.
    vec2 dxdx = dFdx(xy);
    vec2 dxdy = dFdy(xy);
    vec3 slopeX = dFdx(eyeAt);
    vec3 slopeY = dFdy(eyeAt);
    // The box with a millimeter to spare: a ground point on the mesh's boundary is the
    // triangle's by its tolerance, as the prism decal has it. Seams: at the bed the leaf's seam
    // points (texel 13: first texel lo, hi, count, slack), and its slack on the box.
    const float kBoxEps = 1.0e-3;
#ifdef LOCATE_GROUND
    const vec4 seams = vec4(0.0);
#else
    vec4 seams = locate.grid.w > 0.5 ? leafTexel(leaf, 13) : vec4(0.0);
#endif
    bool inside = !front && groundDepth > 0.0 && abs(local.x) <= box.z + kBoxEps + seams.w &&
                  abs(local.y) <= box.w + kBoxEps + seams.w && local.z >= heights.x &&
                  local.z <= heights.y;
    if (!inside)
        discard;

    // The bin's candidates: the first triangle that contains the point.
    int G = int(locate.grid.x);
    ivec2 g = clamp(ivec2((local.xy + box.zw) / (2.0 * box.zw) * float(G)), ivec2(0), ivec2(G - 1));
    uint bin = uint(anchorBin.w) + uint(g.y * G + g.x);
    uvec2 range = texelFetch(bins, wide(bin), 0).rg;
    uint found = kNone;
    uvec4 record = uvec4(0u);
    vec3 bary = vec3(0.0);
    vec2 e1 = vec2(0.0);
    vec2 e2 = vec2(0.0);
    float det = 1.0;
    vec3 c0 = vec3(0.0); // seams: the found triangle's corners (cornerAt)
    vec3 c1 = vec3(0.0);
    vec3 c2 = vec3(0.0);
    for (uint i = 0u; i < range.y && i < 4096u; ++i) {
        uint t = firstTriangle + candidateAt(range.x + i);
        uvec4 tri = texelFetch(triangles, wide(t), 0);
        vec3 k0 = cornerAt(firstVertex, tri.x & 0xffffu, seams, box.xy, anchorBin.xyz, r0, r1, r2);
        vec3 k1 = cornerAt(firstVertex, tri.x >> 16u, seams, box.xy, anchorBin.xyz, r0, r1, r2);
        vec3 k2 = cornerAt(firstVertex, tri.y & 0xffffu, seams, box.xy, anchorBin.xyz, r0, r1, r2);
        vec2 a = k0.xy;
        vec2 ea = k1.xy - a;
        vec2 eb = k2.xy - a;
        vec2 q = local.xy - a;
        float d = ea.x * eb.y - ea.y * eb.x;
        if (abs(d) < 1e-30)
            continue;
        float l1 = (q.x * eb.y - q.y * eb.x) / d;
        float l2 = (ea.x * q.y - ea.y * q.x) / d;
        float l0 = 1.0 - l1 - l2;
        if (l0 >= -kInsideEps && l1 >= -kInsideEps && l2 >= -kInsideEps) {
            found = t;
            record = tri;
            bary = vec3(l0, l1, l2);
            e1 = ea;
            e2 = eb;
            det = d;
            c0 = k0;
            c1 = k1;
            c2 = k2;
            break;
        }
    }
    if (found == kNone)
        discard;
#endif // LOCATE_VISIBILITY
#ifndef LOCATE_GROUND
    if (locate.grid.w > 0.5) {
        // S4: on the triangle's own bed plane, or the pixel is the terrain's or the plane's.
        // Seams: a seam corner's height is its seam point's in the leaf's frame.
        uint firstHeight = offsetOf(leafTexel(leaf, 11).xy);
        uvec3 ids = uvec3(record.x & 0xffffu, record.x >> 16u, record.y & 0xffffu);
        vec3 corners = vec3(
            float(ids.x) < seams.z ? c0.z
                                   : uintBitsToFloat(texelFetch(leafTables, wide(firstHeight + ids.x), 0).r),
            float(ids.y) < seams.z ? c1.z
                                   : uintBitsToFloat(texelFetch(leafTables, wide(firstHeight + ids.y), 0).r),
            float(ids.z) < seams.z ? c2.z
                                   : uintBitsToFloat(texelFetch(leafTables, wide(firstHeight + ids.z), 0).r));
        float bedHeight = dot(bary, corners);
        // Four steps of the stored depth (D32F) here, back through the same projection into
        // the leaf's frame: the depth buffer's own resolution along this pixel's ray.
        float zSteps = groundDepth + 4.0 * exp2(floor(log2(groundDepth)) - 23.0);
        zSteps = locate.decal.z > 0.5 ? zSteps : zSteps * 2.0 - 1.0;
        zSteps = (zSteps - locate.decal.y) / (1.0 + locate.decal.x);
        vec4 eyeSteps = locate.eyeFromClip * vec4(ndc, zSteps, 1.0);
        float depthSteps =
            abs(toLeaf(eyeSteps.xyz / eyeSteps.w, anchorBin.xyz, r0, r1, r2).z - local.z);
        float bedTolerance = 0.001 + 1.0e-5 * length(eyeAt) + depthSteps;
        float offBed = abs(local.z - bedHeight);
        // Bed fix B-F: a near leaf's box beside its forward-shaded triangles paints only where
        // they cannot, a grid's depth past the test's own tolerance.
        if (offBed > bedTolerance + farTolerance || (gridOnly != 0u && offBed <= bedTolerance))
            discard;
        // The derivatives from the bed plane itself (the header says why), this pixel's own
        // ray included, so a depth's last bits never tilt the normal.
        vec3 n = cross(vec3(e1, corners.y - corners.x), vec3(e2, corners.z - corners.x));
        vec3 onPlane = vec3(local.xy, bedHeight);
        vec3 eye0, eyeX, eyeY;
        bool ok0, okX, okY;
        vec3 p0 = bedNeighbor(vec2(0.0), z, orthographic, anchorBin.xyz, r0, r1, r2, n, onPlane,
                              eye0, ok0);
        vec3 px = bedNeighbor(vec2(1.0, 0.0), z, orthographic, anchorBin.xyz, r0, r1, r2, n,
                              onPlane, eyeX, okX);
        vec3 py = bedNeighbor(vec2(0.0, 1.0), z, orthographic, anchorBin.xyz, r0, r1, r2, n,
                              onPlane, eyeY, okY);
        if (ok0 && okX && okY) {
            dxdx = px.xy - p0.xy;
            dxdy = py.xy - p0.xy;
            slopeX = eyeX - eye0;
            slopeY = eyeY - eye0;
        }
    }
#endif
#endif // LOCATE_FORWARD
    uint word = record.w;
    uvec3 edgeLocals = uvec3(record.y >> 16u, record.z & 0xffffu, record.z >> 16u);

    // The barycentric coordinates' change per device pixel: their gradients in the scene (constant
    // over the triangle) along the ground point's change across and down the screen.
#ifdef LOCATE_FORWARD
    mat3x2 grad = mat3x2(vec2(baryX.x, baryY.x), vec2(baryX.y, baryY.y), vec2(baryX.z, baryY.z));
#else
    vec2 g1 = vec2(e2.y, -e2.x) / det;
    vec2 g2 = vec2(-e1.y, e1.x) / det;
    vec2 g0 = -g1 - g2;
    mat3x2 grad = mat3x2(vec2(dot(g0, dxdx), dot(g0, dxdy)), vec2(dot(g1, dxdx), dot(g1, dxdy)),
                         vec2(dot(g2, dxdx), dot(g2, dxdy)));
#endif
    vec3 width = max(vec3(abs(grad[0].x) + abs(grad[0].y), abs(grad[1].x) + abs(grad[1].y),
                          abs(grad[2].x) + abs(grad[2].y)),
                     vec3(1e-6));
    uint cell = word & 0xffffffu;
    uint diagonalMask = (word >> 24u) & 7u;

    ivec2 texel = narrow(cell);
    bool cells = locate.stage.x > 0.5;
    bool rest = locate.stage.z > 0.5;
    int fieldCount = int(locate.stage.y + 0.5);
    vec4 color = cells ? texelFetch(cellColors, texel, 0) : vec4(0.0);
    // A cell's flags: bit 0 selected, bit 1 coupled (owner 2026-12-12).
    uint cellFlag = uint(texelFetch(cellFlags, texel, 0).r * 255.0 + 0.5);
    bool selected = rest && (cellFlag & 1u) != 0u;
    bool coupled = rest && (cellFlag & 2u) != 0u;
    bool ring = rest && locate.ring.x > 0.5;
    bool edges = rest && locate.edgeColor.a > 0.0 && locate.edge.x > 0.0;
    bool edgeSelection = rest && locate.exposure.z > 0.0;

    // Device pixels from each edge; a quad's diagonal is no edge.
    vec3 distance = bary / width;
    if ((diagonalMask & 1u) != 0u)
        distance.x = 1e9;
    if ((diagonalMask & 2u) != 0u)
        distance.y = 1e9;
    if ((diagonalMask & 4u) != 0u)
        distance.z = 1e9;
    float nearest = min(distance.x, min(distance.y, distance.z));
    float extent = 1.0 / max(max(width.x, width.y), width.z);
    float fade = clamp(extent / max(locate.edge.z, 1e-3) - 0.5, 0.0, 1.0);

    // The sun on the ground's slope, normalized so level ground keeps its color.
    vec3 normal = normalize(cross(slopeX, slopeY));
    vec3 toEye = orthographic ? vec3(0.0, 0.0, 1.0) : normalize(-eyeAt);
    if (dot(normal, toEye) < 0.0)
        normal = -normal;
    float s = locate.light.w;
    float lit = ((1.0 - s) + s * max(dot(normal, locate.light.xyz), 0.0)) /
                max((1.0 - s) + s * max(dot(locate.up.xyz, locate.light.xyz), 0.0), 1e-3);
    lit *= locate.exposure.x;
    color = vec4(color.rgb * lit * color.a, color.a); // premultiplied from here on

    // Phase D: the fields of this draw over the cells, from the bottom up; their textures are
    // in the topology's triangle order (Slice D: the record's topology triangle, read here only).
    // S3: with the values up, the record's three vertex ids for the layers read from them.
    uint topology = fieldCount > 0 ? texelFetch(leafTables, wide(found), 0).r : 0u;
    uvec3 vertexIds = uvec3(0u);
    if (fieldCount > 0 && locate.stage.w > 0.5) {
        uint firstVertexId = offsetOf(leafTexel(leaf, 10).zw);
        vertexIds = uvec3(texelFetch(leafTables, wide(firstVertexId + (record.x & 0xffffu)), 0).r,
                          texelFetch(leafTables, wide(firstVertexId + (record.x >> 16u)), 0).r,
                          texelFetch(leafTables, wide(firstVertexId + (record.y & 0xffffu)), 0).r);
    }
    if (fieldCount > 0)
        color = over(fieldColor(0, topology, cell, vertexIds, bary, grad, lit), color);
    if (fieldCount > 1)
        color = over(fieldColor(1, topology, cell, vertexIds, bary, grad, lit), color);

    // C6b: the nearest edge's own stroke when the colors carry one per edge.
    vec4 edgeColor = locate.edgeColor;
    float edgeHalf = locate.edge.x;
    uint nearestEdge = edgeIdAt(firstEdge, distance.x <= distance.y && distance.x <= distance.z
                                               ? edgeLocals.x
                                               : (distance.y <= distance.z ? edgeLocals.y : edgeLocals.z));
    if (edges && locate.edge.w > 0.5) {
        uint id = nearestEdge;
        if (id != kNone) {
            if (locate.edge.w > 1.5) { // S5e E3'(b): the slope rule
                bool steep = texelFetch(edgeWidths, narrow(id), 0).r > locate.slope.x;
                edgeColor = steep ? locate.slopeWide : locate.slopeThin;
                edgeHalf = 0.5 * (steep ? locate.slope.z : locate.slope.y) * locate.viewport.z;
            } else {
                edgeColor = texelFetch(edgeColors, narrow(id), 0);
                edgeHalf = 0.5 * texelFetch(edgeWidths, narrow(id), 0).r * locate.viewport.z;
            }
        }
    }
    // Owner 2026-12-12: a boundary Wall's wireframe stroke in the Wall color (2D's pass 2b).
    if (edges && ring && ((edgeFlagOf(nearestEdge) >> 1u) & 7u) == 7u &&
        locate.ringColor[7].a > 0.0)
        edgeColor = locate.ringColor[7];
    if (edges && edgeColor.a > 0.0 && edgeHalf > 0.0) {
        float edgeMix = (1.0 - smoothstep(edgeHalf - 0.5, edgeHalf + 0.5, nearest)) * fade;
        color = over(premultiplied(edgeColor, edgeMix), color);
    }
    if (ring) {
        // Owner 2026-12-12: each boundary condition edge in its type's color and width at
        // every zoom, with or without the wireframe, not faded (2D's pass 2b).
        uvec3 codes = (uvec3(edgeFlagOf(edgeIdAt(firstEdge, edgeLocals.x)),
                             edgeFlagOf(edgeIdAt(firstEdge, edgeLocals.y)),
                             edgeFlagOf(edgeIdAt(firstEdge, edgeLocals.z))) >> 1u) & 7u;
        for (int k = 0; k < 3; ++k) {
            int code = int(codes[k]);
            if (code == 0 || code == 7 || locate.ringColor[code].a <= 0.0)
                continue;
            float halfWidth = 0.5 * locate.ringWidth[code / 4][code % 4] * locate.viewport.z;
            float cover = 1.0 - smoothstep(halfWidth - 0.5, halfWidth + 0.5, distance[k]);
            color = over(premultiplied(locate.ringColor[code], cover), color);
        }
    }
    if (coupled) {
        // Owner 2026-12-12: a coupled cell's fill, then its outline along its edges (a quad's
        // diagonal is none), over the ring, as 2D draws its coupled cells.
        color = over(premultiplied(locate.coupledFill, 1.0), color);
        float outline = 1.0 - smoothstep(locate.ring.y - 0.5, locate.ring.y + 0.5, nearest);
        color = over(premultiplied(locate.coupledOutline, outline), color);
    }
    if (selected) {
        color = over(premultiplied(locate.selectionFill, 1.0), color);
        float outline = 1.0 - smoothstep(locate.edge.y - 0.5, locate.edge.y + 0.5, nearest);
        color = over(premultiplied(locate.selectionEdge, outline), color);
    }
    if (edgeSelection) {
        // The nearest selected edge of the triangle's (a diagonal is none), in 2D's cyan stroke
        // (MeshPass::kSelectedEdge), not faded.
        float selectedDistance = 1e9;
        if (edgeSelected(edgeIdAt(firstEdge, edgeLocals.x)))
            selectedDistance = min(selectedDistance, distance.x);
        if (edgeSelected(edgeIdAt(firstEdge, edgeLocals.y)))
            selectedDistance = min(selectedDistance, distance.y);
        if (edgeSelected(edgeIdAt(firstEdge, edgeLocals.z)))
            selectedDistance = min(selectedDistance, distance.z);
        float stroke = 1.0 - smoothstep(locate.exposure.z - 0.5, locate.exposure.z + 0.5,
                                        selectedDistance);
        color = over(premultiplied(vec4(0.0, 0.784, 1.0, 0.922), stroke), color);
    }
    fragColor = color.a > 0.0 ? color : vec4(0.0);
    // The ground goes back from the eye by the drape margin under the cells (the decal's rule),
    // under a cell that paints nothing there as well.
    gl_FragDepth = pushedBack(groundDepth, eyeAt);
}
