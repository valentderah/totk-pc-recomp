// VestaSR (vk_vesta.c), the sixth engine of vk_dlaa.c's scene upscaler (scene_upscaler = vesta): a
// temporal upscaler that ships as a FidelityFX API provider for Vulkan in amd_fidelityfx_vk.dll, next to the
// executable (libamd_fidelityfx_vk.so on Linux, amd_fidelityfx_vk.dll on Windows).
#pragma once
#include "vk.h"
#include "vk_ffx.h"   // VkFfxDispatch: the FFX API's upscale inputs, the same VestaSR takes

// VestaSR is the scene upscaler picked at start (vk_dlaa.c vk_upscaler_engine); the device may still lack it.
int vk_vesta_wanted(void);
void vk_vesta_init(void);      // vk_dlaa.c vk_dlaa_init, after the device exists: loads the library and asks it
int vk_vesta_tried(void);      // vk_vesta_init ran (VestaSR picked at start)
int vk_vesta_available(void);  // vk_vesta_init found a FidelityFX API upscaler for this device

// Records VestaSR into cb (every image in GENERAL, left so; no render pass open; recorder drained by the caller). The
// context is made at the first call and again when the output size changes; the scene may be any size up to the
// output. 0 when it failed (logged; VestaSR stays off for the run). VestaSR binds pipelines and descriptors of its own.
int vk_vesta_dispatch(VkCommandBuffer cb, const VkFfxDispatch *d);
void vk_vesta_release(void);         // vk_device.c destroy_all, before the device goes away; harmless when nothing was made
const char *vk_vesta_version(void);  // the provider name the library gave once vk_vesta_init read it, "" before or without
