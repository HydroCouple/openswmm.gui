#version 440

// Scalability S4 (2026-12-12): the bed's depth pass writes no color (the pipeline masks it off);
// the depth alone stands, for the depth copy the locator reads (mesh_bed.vert).

#ifdef LOCATE_VISIBILITY
// Lever B (2026-12-16; mesh_bed_visible.frag.qsb): the triangle's id (mesh_bed.vert's) into
// MeshPass's own R32UI target, with the depth.
layout(location = 0) flat in uint visibleId;
layout(location = 0) out uint fragId;

void main()
{
    fragId = visibleId;
}
#else
layout(location = 0) out vec4 fragColor;

void main()
{
    fragColor = vec4(0.0);
}
#endif
