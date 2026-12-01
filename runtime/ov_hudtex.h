// Live button prompts' HUD images (ov_hudtex.c)
#pragma once
#include <stdint.h>

// vk_texture.c upload: a texture's storage was uploaded (again: not for the first time); the button guide's images are
// recognised by their bytes on their first upload
void ov_hudtex_upload(uint64_t addr, uint64_t size, uint32_t format, uint32_t w, uint32_t h, int again, int mirrored);
// ov_controls.c: a texture's first upload, which can tell where the Common layout archive is loaded
void ov_controls_upload(uint64_t addr);
