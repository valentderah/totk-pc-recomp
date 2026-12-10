#version 450
#extension GL_EXT_samplerless_texture_functions : require
// Frame generation's picture before the HUD (runtime/vk_fg.cpp hudless_draw): the game's float picture, texel for
// texel, into an R8G8B8A8_SRGB colour attachment. The colour output's sRGB encode then rounds as the game's own last
// draw into its sRGB window texture does, so outside the HUD the copy's bytes equal the window texture's.
layout(location = 0) out vec4 color;
layout(binding = 0) uniform texture2D pic;

void main() {
    color = vec4(texelFetch(pic, ivec2(gl_FragCoord.xy), 0).rgb, 1.0);
}
