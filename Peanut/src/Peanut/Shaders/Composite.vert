#version 450

layout(push_constant) uniform Transform {
    vec4 rectangle;
    vec4 uv;
} transform;

layout(location = 0) out vec2 texcoord;

void main()
{
    const vec2 corners[4] = vec2[](vec2(0, 0), vec2(1, 0), vec2(0, 1), vec2(1, 1));
    vec2 corner = corners[gl_VertexIndex];
    texcoord = transform.uv.xy + corner * transform.uv.zw;
    gl_Position = vec4(transform.rectangle.xy + corner * transform.rectangle.zw, 0.0, 1.0);
}
