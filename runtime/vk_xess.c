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
void vk_xess_instance_exts(const char **ext, uint32_t *n, uint32_t max) { (void)ext, (void)n, (void)max; }
void vk_xess_device_exts(const VkExtensionProperties *have, uint32_t nhave, const char **ext, uint32_t *n, uint32_t max) {
    (void)have, (void)nhave, (void)ext, (void)n, (void)max;
}
void vk_xess_device_features(void **chain) { (void)chain; }
void vk_xess_init(void) {}
int vk_xess_tried(void) { return 0; }
int vk_xess_available(void) { return 0; }
int vk_xess_dispatch(VkCommandBuffer cb, const VkXessDispatch *d) { return (void)cb, (void)d, 0; }
void vk_xess_release(void) {}
const char *vk_xess_version(void) { return ""; }
#else
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// --- clean-room XeSS ABI (xess.h / xess_vk.h, SDK 3.0.2): only what the loader and the two calls need. No SDK header
// --- is included or redistributed; these declarations mirror the published C ABI, as ffx_api_min.h mirrors FSR's.
typedef enum { XESS_RESULT_WARNING_NONHW_SUPPORTED = 1, XESS_RESULT_SUCCESS = 0, XESS_RESULT_ERROR_UNSUPPORTED = -1 } xess_result_t;
typedef enum { XESS_QUALITY_SETTING_ULTRA_PERFORMANCE = 100, XESS_QUALITY_SETTING_PERFORMANCE = 101,
               XESS_QUALITY_SETTING_BALANCED = 102, XESS_QUALITY_SETTING_QUALITY = 103,
               XESS_QUALITY_SETTING_ULTRA_QUALITY = 104, XESS_QUALITY_SETTING_ULTRA_QUALITY_PLUS = 105,
               XESS_QUALITY_SETTING_AA = 106 } xess_quality_settings_t;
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
typedef xess_result_t (*PFN_xessVKGetRequiredInstanceExtensions)(uint32_t *, const char *const **, uint32_t *);
typedef xess_result_t (*PFN_xessVKGetRequiredDeviceExtensions)(VkInstance, VkPhysicalDevice, uint32_t *, const char *const **);
typedef xess_result_t (*PFN_xessVKGetRequiredDeviceFeatures)(VkInstance, VkPhysicalDevice, void **);

static struct {
    HMODULE lib;
    PFN_xessVKCreateContext create;
    PFN_xessVKInit init;
    PFN_xessVKExecute execute;
    PFN_xessDestroyContext destroy;
    PFN_xessVKGetRequiredInstanceExtensions req_inst;
    PFN_xessVKGetRequiredDeviceExtensions req_devext;
    PFN_xessVKGetRequiredDeviceFeatures req_devfeat;
    xess_context_handle_t ctx;
    int load_tried, tried, available, initialized, unusable;
    uint32_t ow, oh;
    struct { VkImage image; VkImageView view; VkFormat format; } views[4];
    VkPipelineCache pipe_cache;
    char cache_path[PLAT_PATH_MAX * 2];
    size_t cache_saved_size;
    char version[32];
} X;

static void xess_cache_load(VkCtx *c) {
    if (!c || X.pipe_cache) return;
    if (!X.cache_path[0]) {
        char exe[PLAT_PATH_MAX * 2];
        int n = plat_exe_path(exe, sizeof exe);
        if (n > 0 && n < (int)sizeof exe) {
            char *cut = plat_last_sep(exe);
            if (cut) {
                *cut = 0;
                snprintf(X.cache_path, sizeof X.cache_path, "%s/xess-pipeline-cache.bin", exe);
            }
        }
    }
    void *data = NULL;
    size_t size = 0;
    FILE *f = X.cache_path[0] ? fopen(X.cache_path, "rb") : NULL;
    if (f) {
        fseek(f, 0, SEEK_END);
        long len = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (len > (long)sizeof(VkPipelineCacheHeaderVersionOne) && (data = malloc((size_t)len)) &&
            fread(data, 1, (size_t)len, f) == (size_t)len)
            size = (size_t)len;
        fclose(f);
        if (size) {
            VkPipelineCacheHeaderVersionOne h;
            memcpy(&h, data, sizeof h);
            if (h.headerVersion != VK_PIPELINE_CACHE_HEADER_VERSION_ONE || h.vendorID != c->props.vendorID ||
                h.deviceID != c->props.deviceID ||
                memcmp(h.pipelineCacheUUID, c->props.pipelineCacheUUID, VK_UUID_SIZE) != 0) {
                rt_log("xess: %s was written by another device or driver; starting empty", X.cache_path);
                size = 0;
            }
        }
    }
    if (size) rt_log("xess: pipeline cache read: %.1f KB", (double)size / 1024.0);
    VkPipelineCacheCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO,
                                    .initialDataSize = size,
                                    .pInitialData = size ? data : NULL};
    if (vkCreatePipelineCache(c->device, &ci, NULL, &X.pipe_cache) != VK_SUCCESS) {
        ci.initialDataSize = 0;
        ci.pInitialData = NULL;
        if (vkCreatePipelineCache(c->device, &ci, NULL, &X.pipe_cache) != VK_SUCCESS) X.pipe_cache = VK_NULL_HANDLE;
    }
    free(data);
    size_t now = 0;
    if (X.pipe_cache && ci.initialDataSize &&
        vkGetPipelineCacheData(c->device, X.pipe_cache, &now, NULL) == VK_SUCCESS)
        X.cache_saved_size = now;
}

static void xess_cache_save(VkCtx *c) {
    if (!c || !X.pipe_cache || !X.cache_path[0]) return;
    size_t size = 0;
    void *data = NULL;
    int ok = 0;
    for (int tries = 0; tries < 2; tries++) {
        size_t need = 0;
        if (vkGetPipelineCacheData(c->device, X.pipe_cache, &need, NULL) != VK_SUCCESS || !need) break;
        if (!tries && need <= X.cache_saved_size) return;
        size = need + need / 16;
        free(data);
        if (!(data = malloc(size))) break;
        VkResult r = vkGetPipelineCacheData(c->device, X.pipe_cache, &size, data);
        if (r == VK_SUCCESS) {
            ok = 1;
            break;
        }
        if (r != VK_INCOMPLETE) break;
    }
    if (ok) {
        if (plat_file_write_atomic(X.cache_path, data, size)) {
            X.cache_saved_size = size;
            rt_log("xess: pipeline cache saved: %.1f KB", (double)size / 1024.0);
        } else {
            rt_log("xess: cannot write %s", X.cache_path);
        }
    }
    free(data);
}

int vk_xess_wanted(void) {
    const char *v = cfg_scene_upscaler();
    return v && !strcmp(v, "xess");
}

// The SDK reports a fallback (a non-Intel GPU runs the DP4a shaders: XESS_RESULT_WARNING_NONHW_SUPPORTED) as a
// positive code; only a negative result is a failure.
static int xess_ok(xess_result_t r) { return r >= 0; }

static int xess_listed(const char *const *list, uint32_t n, const char *s) {
    for (uint32_t i = 0; i < n; i++)
        if (!strcmp(list[i], s)) return 1;
    return 0;
}

// libxess.dll, next to the executable (then the search path), loaded once: the queries before vkCreateDevice and
// vk_xess_init all call it. 1 when the library and the four core entry points are there.
static int xess_load(void) {
    if (X.lib) return X.create != NULL;
    if (X.load_tried) return 0;
    X.load_tried = 1;

    wchar_t wpath[MAX_PATH + 64];
    DWORD len = GetModuleFileNameW(NULL, wpath, MAX_PATH);
    if (len && len < MAX_PATH) {
        while (len && wpath[len - 1] != L'\\') len--;
        wpath[len] = 0;
        wcscat(wpath, L"libxess.dll");
        X.lib = LoadLibraryExW(wpath, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    }
    if (!X.lib) X.lib = LoadLibraryA("libxess.dll");
    if (!X.lib) { rt_log("xess: libxess.dll not found next to the executable; XeSS off"); return 0; }

    X.create  = (PFN_xessVKCreateContext)(void *)GetProcAddress(X.lib, "xessVKCreateContext");
    X.init    = (PFN_xessVKInit)(void *)GetProcAddress(X.lib, "xessVKInit");
    X.execute = (PFN_xessVKExecute)(void *)GetProcAddress(X.lib, "xessVKExecute");
    X.destroy = (PFN_xessDestroyContext)(void *)GetProcAddress(X.lib, "xessDestroyContext");
    X.req_inst = (PFN_xessVKGetRequiredInstanceExtensions)(void *)GetProcAddress(X.lib, "xessVKGetRequiredInstanceExtensions");
    X.req_devext = (PFN_xessVKGetRequiredDeviceExtensions)(void *)GetProcAddress(X.lib, "xessVKGetRequiredDeviceExtensions");
    X.req_devfeat = (PFN_xessVKGetRequiredDeviceFeatures)(void *)GetProcAddress(X.lib, "xessVKGetRequiredDeviceFeatures");
    if (!X.create || !X.init || !X.execute || !X.destroy) {
        rt_log("xess: libxess.dll missing xessVK entry points; XeSS off");
        FreeLibrary(X.lib);
        X.lib = NULL;
        X.create = NULL;
        X.init = NULL;
        X.execute = NULL;
        X.destroy = NULL;
        X.req_inst = NULL;
        X.req_devext = NULL;
        X.req_devfeat = NULL;
        return 0;
    }
    return 1;
}

// xessVKGetRequiredInstanceExtensions: what the VkInstance must enable before xessVKCreateContext. The strings are
// the library's, not copied or freed.
void vk_xess_instance_exts(const char **ext, uint32_t *n, uint32_t max) {
    if (!vk_xess_wanted() || !xess_load() || !X.req_inst) return;
    uint32_t cnt = 0, min_api = 0;
    const char *const *req = NULL;
    xess_result_t r = X.req_inst(&cnt, &req, &min_api);
    if (!xess_ok(r) || (cnt && !req)) { rt_log("xess: xessVKGetRequiredInstanceExtensions failed (%d); XeSS off", (int)r); X.unusable = 1; return; }
    if (min_api > VK_API_VERSION_1_3)
        rt_log("xess: asks for Vulkan %u.%u; the app makes 1.3", VK_API_VERSION_MAJOR(min_api), VK_API_VERSION_MINOR(min_api));
    for (uint32_t i = 0; i < cnt; i++) {
        if (xess_listed(ext, *n, req[i])) continue;
        if (*n >= max) {
            rt_log("xess: no room for required instance extension %s; XeSS off", req[i]);
            X.unusable = 1;
            return;
        }
        ext[(*n)++] = req[i];
    }
}

// xessVKGetRequiredDeviceExtensions: the extensions the device must enable before xessVKCreateContext. A required
// extension the device lacks turns XeSS off (the SDK said the device supports the list, so this is a driver gap).
void vk_xess_device_exts(const VkExtensionProperties *have, uint32_t nhave, const char **ext, uint32_t *n, uint32_t max) {
    if (!vk_xess_wanted() || X.unusable || !xess_load() || !X.req_devext) return;
    uint32_t cnt = 0;
    const char *const *req = NULL;
    xess_result_t r = X.req_devext(vk_instance(), vk_phys(), &cnt, &req);
    if (!xess_ok(r) || (cnt && !req)) { rt_log("xess: xessVKGetRequiredDeviceExtensions failed (%d); XeSS off", (int)r); X.unusable = 1; return; }
    for (uint32_t i = 0; i < cnt; i++) {
        int ok = 0;
        for (uint32_t k = 0; k < nhave && !ok; k++) ok = !strcmp(have[k].extensionName, req[i]);
        if (!ok) { rt_log("xess: the device lacks %s, which XeSS asks for; XeSS off", req[i]); X.unusable = 1; }
        else if (!xess_listed(ext, *n, req[i])) {
            if (*n >= max) { rt_log("xess: no room for required device extension %s; XeSS off", req[i]); X.unusable = 1; }
            else ext[(*n)++] = req[i];
        }
    }
}

// xessVKGetRequiredDeviceFeatures: the SDK patches the chain it is given (fields and new structures) and may hand
// back another head, which the caller chains into VkDeviceCreateInfo.pNext.
void vk_xess_device_features(void **chain) {
    if (!vk_xess_wanted() || X.unusable || !xess_load() || !X.req_devfeat) return;
    xess_result_t r = X.req_devfeat(vk_instance(), vk_phys(), chain);
    if (!xess_ok(r)) { rt_log("xess: xessVKGetRequiredDeviceFeatures failed (%d); XeSS off", (int)r); X.unusable = 1; }
}

void vk_xess_init(void) {
    if (X.tried) return;
    X.tried = 1;
    if (!vk_xess_wanted() || X.unusable || !xess_load()) return;

    xess_result_t r = X.create(vk_ctx()->instance, vk_ctx()->phys, vk_ctx()->device, &X.ctx);
    if (!xess_ok(r) || !X.ctx) { rt_log("xess: xessVKCreateContext failed (%d); XeSS off", (int)r); return; }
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

// The XeSS quality setting from the scene's share of the output width: XeSS 1.3+ scales 1.0 (native AA), 1.3
// ultra quality plus, 1.5 ultra quality, 1.7 quality, 2.0 balanced, 2.3 performance, 3.0 ultra performance. The
// scene size is what resolution.c set (TOTK_DLSS or render_scale), so the preset follows it; the thresholds are
// the geometric midpoints between the scale factors.
static xess_quality_settings_t quality_for(uint32_t w, uint32_t ow) {
    if (w >= ow) return XESS_QUALITY_SETTING_AA;
    double s = (double)ow / w;
    return s < 1.15 ? XESS_QUALITY_SETTING_AA
         : s < 1.40 ? XESS_QUALITY_SETTING_ULTRA_QUALITY_PLUS
         : s < 1.60 ? XESS_QUALITY_SETTING_ULTRA_QUALITY
         : s < 1.85 ? XESS_QUALITY_SETTING_QUALITY
         : s < 2.15 ? XESS_QUALITY_SETTING_BALANCED
         : s < 2.65 ? XESS_QUALITY_SETTING_PERFORMANCE
                    : XESS_QUALITY_SETTING_ULTRA_PERFORMANCE;
}

int vk_xess_dispatch(VkCommandBuffer cb, const VkXessDispatch *d) {
    if (!X.available || !X.ctx || !d) return 0;
    if (d->color.width > d->out.width || d->color.height > d->out.height) {
        static int warned;
        if (!warned++) rt_log("xess: scene %ux%u exceeds output %ux%u; XeSS skipped",
                              d->color.width, d->color.height, d->out.width, d->out.height);
        return 0;
    }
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
        // Pipeline building is left to init.
        VkCtx *vc = vk_ctx();
        xess_cache_load(vc);
        xess_vk_init_params_t ip = {.outputResolution = {d->out.width, d->out.height},
                                    .qualitySetting = quality_for(d->color.width, d->out.width),
                                    .initFlags = 0, .pipelineCache = X.pipe_cache};
        xess_result_t r = X.init(X.ctx, &ip);
        rt_log("xess: xessVKInit %ux%u (quality %d) returned %d", d->out.width, d->out.height,
               (int)ip.qualitySetting, (int)r);
        if (!xess_ok(r)) { X.available = 0; return 0; }
        xess_cache_save(vc);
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
    if (!xess_ok(r)) { rt_log("xess: xessVKExecute failed (%d)", (int)r); return 0; }
    return 1;
}

void vk_xess_release(void) {
    VkCtx *vc = vk_ctx();
    // vk_backend_shutdown() drains dead[] via vk_mem_shutdown() before vk_shutdown() calls us,
    // so destroy cached views immediately before vkDestroyDevice().
    for (int i = 0; i < 4; i++) {
        if (vc && X.views[i].view) vkDestroyImageView(vc->device, X.views[i].view, NULL);
        memset(&X.views[i], 0, sizeof X.views[i]);
    }
    if (X.ctx && X.destroy) X.destroy(X.ctx);
    X.ctx = NULL;
    if (vc && X.pipe_cache) {
        xess_cache_save(vc);
        vkDestroyPipelineCache(vc->device, X.pipe_cache, NULL);
        X.pipe_cache = VK_NULL_HANDLE;
    }
    if (X.lib) FreeLibrary(X.lib);
    memset(&X, 0, sizeof X);
}

const char *vk_xess_version(void) { return X.version; }
#endif
