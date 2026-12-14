// Intel XeSS for the scene upscaler (vk_xess.h). The XeSS SDK ships its Vulkan super-resolution behind one library,
// libxess, whose xess_vk.h offers xessVKCreateContext / xessVKExecute. The library is loaded from the executable's
// folder at run time; no SDK code is compiled in, only the ABI declared clean-room below, as vk_dlaa.c declares the
// NGX entry points. XeSS decides for itself how to run on a device: Arc's XMX matrix units where present, a DP4a
// shader path otherwise, so no GPU is ruled out before init (the SDK returns XESS_RESULT_WARNING_NONHW_SUPPORTED or
// an error when it cannot).
//
// Intel publishes libxess.dll (Windows) only. No native libxess.so exists yet (intel/xess#71); the Linux branch is
// therefore no-ops and vk_dlaa.c reports UPSCALER_MISSING_OS, as FSR 4 does. The Windows branch below loads the
// library and records XeSS dispatches; this path has not yet been exercised against the shipping library.
#include "vk_xess.h"

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"

#ifndef _WIN32
int vk_xess_wanted(void) { return 0; }
void vk_xess_device_exts(const VkExtensionProperties *have, uint32_t nhave, const char **ext, uint32_t *n, uint32_t max) {
    (void)have, (void)nhave, (void)ext, (void)n, (void)max;
}
void vk_xess_init(void) {}
int vk_xess_tried(void) { return 0; }
int vk_xess_available(void) { return 0; }
int vk_xess_dispatch(VkCommandBuffer cb, const VkXessDispatch *d) { return (void)cb, (void)d, 0; }
void vk_xess_release(void) {}
const char *vk_xess_version(void) { return ""; }
#else
#include <windows.h>
#include <stdio.h>
#include <string.h>

// --- clean-room XeSS ABI (xess.h / xess_vk.h, SDK 3.0.2): only what the loader and the two calls need. No SDK header
// --- is included or redistributed; these declarations mirror the published C ABI, as ffx_api_min.h mirrors FSR's.
typedef enum { XESS_RESULT_WARNING_NONHW_SUPPORTED = 1, XESS_RESULT_SUCCESS = 0, XESS_RESULT_ERROR_UNSUPPORTED = -1 } xess_result_t;
typedef enum { XESS_QUALITY_SETTING_PERFORMANCE = 101, XESS_QUALITY_SETTING_BALANCED = 102,
               XESS_QUALITY_SETTING_QUALITY = 103, XESS_QUALITY_SETTING_ULTRA_QUALITY = 104 } xess_quality_settings_t;
typedef struct xess_context_handle_t *xess_context_handle_t;
typedef struct { int32_t x, y; } xess_coord_t;
typedef struct { uint32_t x, y; } xess_2d_t;
typedef struct {
    VkImageView imageView;
    VkImage image;
    VkImageSubresourceRange subresourceRange;
    VkFormat format;
    unsigned int width, height;
} xess_vk_image_view_info;
typedef struct {
    xess_vk_image_view_info colorTexture, velocityTexture, depthTexture;
    xess_vk_image_view_info exposureScaleTexture, responsivePixelMaskTexture, outputTexture;
    float jitterOffsetX, jitterOffsetY, exposureScale;
    uint32_t resetHistory, inputWidth, inputHeight;
    xess_coord_t inputColorBase, inputMotionVectorBase, inputDepthBase;
    xess_coord_t inputResponsiveMaskBase, reserved0, outputColorBase;
} xess_vk_execute_params_t;
typedef struct {
    xess_2d_t outputResolution;
    xess_quality_settings_t qualitySetting;
    uint32_t initFlags;
    uint32_t creationNodeMask, visibleNodeMask;
    VkDeviceMemory tempBufferHeap;
    uint64_t bufferHeapOffset;
    VkDeviceMemory tempTextureHeap;
    uint64_t textureHeapOffset;
    VkPipelineCache pipelineCache;
} xess_vk_init_params_t;

typedef xess_result_t (*PFN_xessVKCreateContext)(VkInstance, VkPhysicalDevice, VkDevice, xess_context_handle_t *);
typedef xess_result_t (*PFN_xessVKInit)(xess_context_handle_t, const xess_vk_init_params_t *);
typedef xess_result_t (*PFN_xessVKExecute)(xess_context_handle_t, VkCommandBuffer, const xess_vk_execute_params_t *);
typedef xess_result_t (*PFN_xessDestroyContext)(xess_context_handle_t);
typedef xess_result_t (*PFN_xessGetVersion)(void *);

static struct {
    HMODULE lib;
    PFN_xessVKCreateContext create;
    PFN_xessVKInit init;
    PFN_xessVKExecute execute;
    PFN_xessDestroyContext destroy;
    xess_context_handle_t ctx;
    int tried, available, initialized;
    uint32_t ow, oh;
    struct { VkImage image; VkImageView view; VkFormat format; } views[4];
    char version[32];
} X;

int vk_xess_wanted(void) {
    const char *v = cfg_scene_upscaler();
    return v && !strcmp(v, "xess");
}

void vk_xess_device_exts(const VkExtensionProperties *have, uint32_t nhave, const char **ext, uint32_t *n, uint32_t max) {
    // XeSS's Vulkan backend requests the device extensions it needs through xessVKGetRequiredDeviceExtensions at init
    // time rather than ahead of device creation; nothing to add here until that query is wired in vk_xess_init.
    (void)have, (void)nhave, (void)ext, (void)n, (void)max;
}

void vk_xess_init(void) {
    if (X.tried) return;
    X.tried = 1;
    if (!vk_xess_wanted()) return;

    char exe[1024], path[1024 + 32];
    if (plat_exe_path(exe, sizeof exe)) {
        char *last = plat_last_sep(exe);
        if (last) { snprintf(path, sizeof path, "%.*s/libxess.dll", (int)(last - exe), exe); X.lib = LoadLibraryA(path); }
    }
    if (!X.lib) X.lib = LoadLibraryA("libxess.dll");
    if (!X.lib) { rt_log("xess: libxess.dll not found next to the executable; XeSS off"); return; }

    X.create  = (PFN_xessVKCreateContext)(void *)GetProcAddress(X.lib, "xessVKCreateContext");
    X.init    = (PFN_xessVKInit)(void *)GetProcAddress(X.lib, "xessVKInit");
    X.execute = (PFN_xessVKExecute)(void *)GetProcAddress(X.lib, "xessVKExecute");
    X.destroy = (PFN_xessDestroyContext)(void *)GetProcAddress(X.lib, "xessDestroyContext");
    if (!X.create || !X.init || !X.execute || !X.destroy) { rt_log("xess: libxess.dll missing xessVK entry points; XeSS off"); return; }

    xess_result_t r = X.create(vk_ctx()->instance, vk_ctx()->phys, vk_ctx()->device, &X.ctx);
    if (r != XESS_RESULT_SUCCESS || !X.ctx) { rt_log("xess: xessVKCreateContext failed (%d); XeSS off", (int)r); return; }
    snprintf(X.version, sizeof X.version, "XeSS");
    X.available = 1;
    rt_log("xess: libxess loaded, context created");
}

int vk_xess_tried(void) { return X.tried; }
int vk_xess_available(void) { return X.available; }

// Retire replaced views through the runtime's timeline-aware deferred destruction: a previous
// dispatch can still be in flight, or even recorded in the current command buffer.
static void retire_views(void) {
    for (int i = 0; i < 4; i++) {
        vk_defer_view(X.views[i].view);
        memset(&X.views[i], 0, sizeof X.views[i]);
    }
}

static int image_info(int slot, const VkXessImage *im, VkImageAspectFlags aspect, xess_vk_image_view_info *info) {
    VkImageSubresourceRange range = {aspect, 0, 1, 0, 1};
    if (X.views[slot].image != im->image || X.views[slot].format != im->format || !X.views[slot].view) {
        vk_defer_view(X.views[slot].view);
        memset(&X.views[slot], 0, sizeof X.views[slot]);
        VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = im->image,
                                    .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = im->format, .subresourceRange = range};
        VkResult r = vkCreateImageView(vk_ctx()->device, &vi, NULL, &X.views[slot].view);
        if (r != VK_SUCCESS) { rt_log("xess: vkCreateImageView failed (%d)", (int)r); return 0; }
        X.views[slot].image = im->image;
        X.views[slot].format = im->format;
    }
    *info = (xess_vk_image_view_info){X.views[slot].view, im->image, range, im->format, im->width, im->height};
    return 1;
}

static void transition_inputs(VkCommandBuffer cb, const VkXessDispatch *d, int to_read) {
    const VkXessImage *images[3] = {&d->color, &d->mv, &d->depth};
    VkImageMemoryBarrier barriers[3] = {0};
    for (int i = 0; i < 3; i++) {
        barriers[i] = (VkImageMemoryBarrier){.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = to_read ? VK_ACCESS_MEMORY_WRITE_BIT : VK_ACCESS_SHADER_READ_BIT,
            .dstAccessMask = to_read ? VK_ACCESS_SHADER_READ_BIT : VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
            .oldLayout = to_read ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .newLayout = to_read ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_GENERAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = images[i]->image,
            .subresourceRange = {i == 2 ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    }
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         0, 0, NULL, 0, NULL, 3, barriers);
}

int vk_xess_dispatch(VkCommandBuffer cb, const VkXessDispatch *d) {
    if (!X.available || !X.ctx || !d) return 0;
    if (!X.initialized || X.ow != d->out.width || X.oh != d->out.height) {
        if (X.initialized) {
            // As in fsr3_dispatch, synchronize queued work before replacing SDK state.
            vk_queue_lock();
            VkResult idle = vkDeviceWaitIdle(vk_ctx()->device);
            vk_queue_unlock();
            if (idle != VK_SUCCESS) { rt_log("xess: device wait failed (%d)", (int)idle); X.available = 0; return 0; }
            retire_views();
        }
        // FSR3 uses standard finite depth and render-resolution, unjittered pixel MVs:
        // no inverted-depth, high-resolution-MV or NDC-velocity flags are appropriate.
        // The fixed performance mode matches the 4K default; pipeline building is left to init.
        xess_vk_init_params_t ip = {.outputResolution = {d->out.width, d->out.height},
                                    .qualitySetting = XESS_QUALITY_SETTING_PERFORMANCE,
                                    .initFlags = 0, .pipelineCache = VK_NULL_HANDLE};
        xess_result_t r = X.init(X.ctx, &ip);
        rt_log("xess: xessVKInit %ux%u returned %d", d->out.width, d->out.height, (int)r);
        if (r != XESS_RESULT_SUCCESS) { X.available = 0; return 0; }
        X.initialized = 1;
        X.ow = d->out.width; X.oh = d->out.height;
    }
    xess_vk_execute_params_t p = {0};
    if (!image_info(0, &d->color, VK_IMAGE_ASPECT_COLOR_BIT, &p.colorTexture) ||
        !image_info(1, &d->mv, VK_IMAGE_ASPECT_COLOR_BIT, &p.velocityTexture) ||
        !image_info(2, &d->depth, VK_IMAGE_ASPECT_DEPTH_BIT, &p.depthTexture) ||
        !image_info(3, &d->out, VK_IMAGE_ASPECT_COLOR_BIT, &p.outputTexture)) {
        X.available = 0;
        return 0;
    }
    // FSR3 passes render-pixel jitter unchanged; XeSS's default uses the same units.
    p.jitterOffsetX = d->jx; p.jitterOffsetY = d->jy;
    p.exposureScale = 1.0f; p.resetHistory = d->reset != 0;
    p.inputWidth = d->color.width; p.inputHeight = d->color.height;
    transition_inputs(cb, d, 1);
    xess_result_t r = X.execute(X.ctx, cb, &p);
    transition_inputs(cb, d, 0);
    if (r != XESS_RESULT_SUCCESS) { rt_log("xess: xessVKExecute failed (%d)", (int)r); return 0; }
    return 1;
}

void vk_xess_release(void) {
    retire_views();
    if (X.ctx && X.destroy) X.destroy(X.ctx);
    X.ctx = NULL;
    if (X.lib) FreeLibrary(X.lib);
    X.lib = NULL;
    X.available = 0;
}

const char *vk_xess_version(void) { return X.version; }
#endif
