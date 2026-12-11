#version 450

void main() {
    const vec2 positions[3] = vec2[3](vec2(-1, -1), vec2(1, -1), vec2(0, 1));
    gl_Position = vec4(positions[gl_VertexIndex], 0.75, 1.0);
}
