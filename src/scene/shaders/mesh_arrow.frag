#version 440

// 3D globe viewer P5.8b: a velocity arrow's color (mesh_arrow.vert), premultiplied for the
// pass's premultiplied-over blend.

layout(location = 0) in vec4 paint; // straight RGBA

layout(location = 0) out vec4 fragColor;

void main()
{
    fragColor = vec4(paint.rgb * paint.a, paint.a);
}
