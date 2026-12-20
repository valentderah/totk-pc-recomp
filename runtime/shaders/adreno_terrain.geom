#version 450
// Keep the terrain triangle and its vertex order intact. The material ID at location 3
// must still come from the provoking vertex, not be interpolated across the triangle.
layout(triangles) in;
layout(triangle_strip, max_vertices = 3) out;
// Match the vertex block after vk_pipeline.c spirv_fixup removes unused CullDistance.
// The terrain vertex shader does not write clip distances and draws only triangles.
in gl_PerVertex {
    vec4 gl_Position;
    float gl_PointSize;
    float gl_ClipDistance[8];
} gl_in[];
out gl_PerVertex { invariant vec4 gl_Position; };

layout(location = 0) in vec4 v0[];
layout(location = 1) in vec4 v1[];
layout(location = 2) in vec4 v2[];
layout(location = 3) in vec4 v3[];
layout(location = 4) in vec4 v4[];
layout(location = 5) in vec4 v5[];
layout(location = 0) out vec4 f0;
layout(location = 1) out vec4 f1;
layout(location = 2) out vec4 f2;
layout(location = 3) flat out vec4 f3;
layout(location = 4) out vec4 f4;
layout(location = 5) out vec4 f5;

void main() {
    for (int i = 0; i < 3; i++) {
        gl_Position = gl_in[i].gl_Position;
        f0 = v0[i];
        f1 = v1[i];
        f2 = v2[i];
        f3 = v3[i];
        f4 = v4[i];
        f5 = v5[i];
        EmitVertex();
    }
    EndPrimitive();
}
