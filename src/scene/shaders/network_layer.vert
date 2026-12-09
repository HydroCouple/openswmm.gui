#version 440

// 3D globe viewer P4.8 (R27): one triangle over the viewport, for network_layer.frag.

out gl_PerVertex { vec4 gl_Position; };

void main()
{
    vec2 corner = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
    gl_Position = vec4(corner * 2.0 - 1.0, 0.5, 1.0);
}
