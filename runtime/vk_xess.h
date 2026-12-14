// Intel XeSS (vk_xess.c), the fifth engine of vk_dlaa.c's scene upscaler (scene_upscaler = xess): the frame DLSS, FSR
// 3.1 and FSR 4 get goes to XeSS through Intel's XeSS SDK library, libxess (libxess.dll next to the executable), via
// the SDK's Vulkan API (xess_vk.h: xessVKCreateContext / xessVKExecute). No SDK code is compiled in, only the ABI the
// loader needs, declared clean-room the way vk_dlaa.c declares NVIDIA's NGX entry points.
//
// Intel publishes a Windows libxess.dll only; the SDK's Vulkan API is cross-platform but no native libxess.so exists
// yet (intel/xess#71 — "in the works, no public ETA"). The one Linux XMX-XeSS path today is a Proton-prefix layer
// (igdext64.dll swap + a Vulkan layer injecting CM kernels into Mesa ANV, HHHHanasak1/xess-xmx-linux), which a native
// Vulkan app such as this recomp cannot load. So on Linux every call here does nothing and the menu reports
// UPSCALER_MISSING_OS, exactly as FSR 4 (vk_ffx.c) does. When Intel ships libxess.so, the Windows branch's loader and
// dispatch become the native path unchanged but for the library name.
#pragma once
#include "vk.h"

// XeSS is the scene upscaler picked at start (vk_dlaa.c vk_upscaler_engine); the device may still lack it.
int vk_xess_wanted(void);
// vk_device.c, while it builds the instance: any extensions XeSS's kernels need join the list
// (xessVKGetRequiredInstanceExtensions).
void vk_xess_instance_exts(const char **ext, uint32_t *n, uint32_t max);
// vk_device.c, while it builds the device: any extensions XeSS's kernels use join the list when the device has them.
void vk_xess_device_exts(const VkExtensionProperties *have, uint32_t nhave, const char **ext, uint32_t *n, uint32_t max);
// vk_device.c, just before vkCreateDevice: xessVKGetRequiredDeviceFeatures patches the chain it is given (fields
// and new structures) and may hand back another head, which is what the caller must chain.
void vk_xess_device_features(void **chain);
void vk_xess_init(void);      // vk_dlaa.c vk_dlaa_init, after the device exists: loads libxess and makes the context
int vk_xess_tried(void);      // vk_xess_init ran (XeSS picked at start, on Windows)
int vk_xess_available(void);  // vk_xess_init found XeSS for this device

typedef struct {   // one image XeSS reads or writes, in VK_IMAGE_LAYOUT_GENERAL, level 0 and layer 0
    VkImage image;
    VkFormat format;
    uint32_t width, height;
} VkXessImage;

typedef struct {
    VkXessImage color;          // the scene's light (R11G11B10F or RGBA16F, linear), the render size
    VkXessImage depth;          // its D32F depth, standard direction (0 near), finite far plane
    VkXessImage mv;             // RG16F motion vectors as vk_fsr3.h Fsr3Frame.mv (render pixels, without the jitter)
    VkXessImage out;            // RGBA16F with storage, the output size
    float jx, jy;               // this frame's jitter, render pixels (window x right, y down), as the scene was drawn
    float sharpness;            // XeSS's optional sharpening, 0..1; 0: none
    int reset;                  // a new history
    uint64_t fence;             // the submission's timeline value (VkExec.fence)
} VkXessDispatch;

// Records XeSS into cb (every image in GENERAL, left so; no render pass open; recorder drained by the caller). The
// context is made at the first call and again when the output size changes. 0 when it failed (logged; XeSS stays off
// for the run). XeSS binds pipelines and descriptors of its own.
int vk_xess_dispatch(VkCommandBuffer cb, const VkXessDispatch *d);
void vk_xess_release(void);         // vk_device.c destroy_all, before the device goes away; harmless when nothing was made
const char *vk_xess_version(void);  // "XeSS 2.x.y" once vk_xess_init pinned it, "" before or without
