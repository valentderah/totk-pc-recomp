// DittoSR (vk_dittosr.c), the sixth engine of vk_dlaa.c's scene upscaler (scene_upscaler = dittosr): an MIT-licensed
// temporal upscaler that ships as a FidelityFX API provider for Vulkan in amd_fidelityfx_vk.dll, next to the
// executable. Windows only; elsewhere every call does nothing.
#pragma once
#include "vk.h"
#include "vk_ffx.h"   // VkFfxDispatch: the FFX API's upscale inputs, the same DittoSR takes

// DittoSR is the scene upscaler picked at start (vk_dlaa.c vk_upscaler_engine); the device may still lack it.
int vk_dittosr_wanted(void);
void vk_dittosr_init(void);      // vk_dlaa.c vk_dlaa_init, after the device exists: loads the DLL and asks it
int vk_dittosr_tried(void);      // vk_dittosr_init ran (DittoSR picked at start, on Windows)
int vk_dittosr_available(void);  // vk_dittosr_init found a FidelityFX API upscaler for this device

// Records DittoSR into cb (every image in GENERAL, left so; no render pass open; recorder drained by the caller). The
// context is made at the first call and again when the output size changes; the scene may be any size up to the
// output. 0 when it failed (logged; DittoSR stays off for the run). DittoSR binds pipelines and descriptors of its own.
int vk_dittosr_dispatch(VkCommandBuffer cb, const VkFfxDispatch *d);
void vk_dittosr_release(void);         // vk_device.c destroy_all, before the device goes away; harmless when nothing was made
const char *vk_dittosr_version(void);  // the provider name the DLL gave once vk_dittosr_init read it, "" before or without
