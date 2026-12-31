#version 450
// In place of the game's FXAA at the scene size (runtime/vk_dlaa.c FXAA_SCENE_FS): the tonemapped scene as it is.
// Binding 1 is the game's fragment texture slot 0. From the fork's PR 321, see THIRD_PARTY_NOTICES.md.
layout(binding = 1) uniform sampler2D u_src;
layout(location = 0) out vec4 out_color;

void main() {
    out_color = texelFetch(u_src, ivec2(gl_FragCoord.xy), 0);
}
