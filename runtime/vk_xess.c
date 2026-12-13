// Intel XeSS for the scene upscaler (vk_xess.h). The XeSS SDK ships its Vulkan super-resolution behind one library,
// libxess, whose xess_vk.h offers xessVKCreateContext / xessVKExecute. The library is loaded from the executable's
// folder at run time; no SDK code is compiled in, only the ABI declared clean-room below, as vk_dlaa.c declares the
// NGX entry points. XeSS decides for itself how to run on a device: Arc's XMX matrix units where present, a DP4a
// shader path otherwise, so no GPU is ruled out before init (the SDK returns XESS_RESULT_WARNING_NONHW_SUPPORTED or
// an error when it cannot).
//
// Intel publishes libxess.dll (Windows) only. No native libxess.so exists yet (intel/xess#71); the Linux branch is
// therefore no-ops and vk_dlaa.c reports UPSCALER_MISSING_OS, as FSR 4 does. The Windows branch below loads the
// library and makes the context; the per-frame xessVKExecute dispatch is the one piece still to be wired and is
// marked so — it was written against xess_vk.h (SDK 3.0.2) but not yet exercised against the shipping library.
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
typedef struct { uint32_t x, y; } xess_2d_t;
typedef struct {                           // xess_vk_init_params_t: the device the context binds to
    xess_2d_t outputResolution;
    xess_quality_settings_t qualitySetting;
    uint32_t initFlags;
    uint32_t creationNodeMask, visibleNodeMask;
    VkPhysicalDevice physicalDevice;
    VkDevice device;
    VkInstance instance;
} xess_vk_init_params_t;

typedef xess_result_t (*PFN_xessVKCreateContext)(VkInstance, VkPhysicalDevice, VkDevice, xess_context_handle_t *);
typedef xess_result_t (*PFN_xessVKInit)(xess_context_handle_t, const xess_vk_init_params_t *);
typedef xess_result_t (*PFN_xessVKExecute)(xess_context_handle_t, VkCommandBuffer, const void * /*xess_vk_execute_params_t*/);
typedef xess_result_t (*PFN_xessDestroyContext)(xess_context_handle_t);
typedef xess_result_t (*PFN_xessGetVersion)(void *);

static struct {
    HMODULE lib;
    PFN_xessVKCreateContext create;
    PFN_xessVKInit init;
    PFN_xessVKExecute execute;
    PFN_xessDestroyContext destroy;
    xess_context_handle_t ctx;
    int tried, available;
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
    if (!X.create || !X.init || !X.execute) { rt_log("xess: libxess.dll missing xessVK entry points; XeSS off"); return; }

    xess_result_t r = X.create(vk_ctx()->instance, vk_ctx()->phys, vk_ctx()->device, &X.ctx);
    if (r != XESS_RESULT_SUCCESS || !X.ctx) { rt_log("xess: xessVKCreateContext failed (%d); XeSS off", (int)r); return; }
    snprintf(X.version, sizeof X.version, "XeSS");
    X.available = 1;
    rt_log("xess: libxess loaded, context created");
}

int vk_xess_tried(void) { return X.tried; }
int vk_xess_available(void) { return X.available; }

int vk_xess_dispatch(VkCommandBuffer cb, const VkXessDispatch *d) {
    // PENDING: xess_vk_init_params_t + xess_vk_execute_params_t are filled from d (color/depth/mv/out as VkImageView
    // handles, the jitter and reset flag) and handed to xessVKInit (first call / on an output-size change) then
    // xessVKExecute. Written against xess_vk.h (SDK 3.0.2); not exercised, as no shipping library is available on this
    // developer's host to run it. Returns 0 so a build without the library behaves as "XeSS unavailable".
    (void)cb, (void)d;
    return 0;
}

void vk_xess_release(void) {
    if (X.ctx && X.destroy) X.destroy(X.ctx);
    X.ctx = NULL;
    if (X.lib) FreeLibrary(X.lib);
    X.lib = NULL;
    X.available = 0;
}

const char *vk_xess_version(void) { return X.version; }
#endif
