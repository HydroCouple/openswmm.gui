#version 440

// 3D globe viewer P0: one instanced streak per particle (16 bytes: position, velocity),
// stretched along its velocity in screen space, a fixed width in pixels.

layout(location = 0) in vec2 position; // per instance, meters from the field's center
layout(location = 1) in vec2 velocity; // per instance, meters per second

layout(std140, binding = 0) uniform buf {
    mat4 mvp;
    vec4 params; // x = tail seconds, y = width in pixels, zw = viewport size in pixels
} u;

layout(location = 0) out float along;

out gl_PerVertex { vec4 gl_Position; };

void main()
{
    const vec2 corners[6] = vec2[](vec2(0.0, -1.0), vec2(1.0, -1.0), vec2(1.0, 1.0),
                                   vec2(0.0, -1.0), vec2(1.0, 1.0), vec2(0.0, 1.0));
    vec2 corner = corners[gl_VertexIndex % 6];
    vec4 head = u.mvp * vec4(position, 0.0, 1.0);
    vec4 tail = u.mvp * vec4(position - velocity * u.params.x, 0.0, 1.0);
    vec2 half_ = u.params.zw * 0.5;
    vec2 headPx = head.xy / head.w * half_;
    vec2 tailPx = tail.xy / tail.w * half_;
    vec2 direction = headPx - tailPx;
    float length_ = length(direction);
    direction = length_ > 1.0e-3 ? direction / length_ : vec2(1.0, 0.0);
    vec2 across = vec2(-direction.y, direction.x);
    vec2 pixel = mix(tailPx, headPx, corner.x) + across * corner.y * u.params.y * 0.5;
    vec4 base = mix(tail, head, corner.x);
    gl_Position = vec4(pixel / half_ * base.w, base.z, base.w);
    along = corner.x;
}
