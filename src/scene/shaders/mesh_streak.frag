#version 440

// 3D globe viewer P5.8c: a flow streak's piece (mesh_streak.vert): its color with its edges
// antialiased over one device pixel, premultiplied for the pass's premultiplied-over blend.

layout(location = 0) in vec4 paint;     // straight RGBA
layout(location = 1) in float across;   // device px from the axis
layout(location = 2) in float halfWidth; // device px

layout(location = 0) out vec4 fragColor;

void main()
{
    float coverage = clamp(halfWidth - abs(across) + 0.5, 0.0, 1.0);
    float alpha = paint.a * coverage;
    if (alpha <= 0.0)
        discard;
    fragColor = vec4(paint.rgb * alpha, alpha);
}
