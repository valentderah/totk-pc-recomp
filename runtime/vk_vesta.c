// VestaSR for the scene upscaler (vk_vesta.h). VestaSR (github.com/aldoeliacim/VestaSR, derived from Qualcomm's
// Snapdragon GSR 2) is a light temporal upscaler that ships as a FidelityFX API provider for Vulkan: the provider
// library next to totk (amd_fidelityfx_vk.dll on Windows, libamd_fidelityfx_vk.so on Linux) exports ffxCreateContext /
// ffxQuery / ffxDispatch / ffxDestroyContext and records its passes into the game's command buffer. No VestaSR code
// is compiled in.
//
// That library speaks the FidelityFX API of the FSR 3.1 SDK: the upscaler descriptors are the ffx_api_min.h (SDK 2.4)
// ones, except that the Vulkan backend descriptor's type id is 0x3 there (SDK 2.4: 0x01000003) and there are no
// version descriptors. What VestaSR gets is what FSR 3.1 and FSR 4 get (vk_dlaa.c fsr_evaluate): the R11G11B10F light
// target as linear HDR colour, the D32F scene depth (standard direction, the far plane finite), motion vectors at the
// render size in render pixels without the jitter (motionVectorScale 1), the jitter the scene was drawn with, the
// camera's planes and field of view.
#include "vk_vesta.h"

#include "cfg.h"
#include "host.h"

#if !defined(_WIN32) && !defined(__linux__)
int vk_vesta_wanted(void) { return 0; }
void vk_vesta_init(void) {}
int vk_vesta_tried(void) { return 0; }
int vk_vesta_available(void) { return 0; }
int vk_vesta_dispatch(VkCommandBuffer cb, const VkFfxDispatch *d) { return (void)cb, (void)d, 0; }
void vk_vesta_release(void) {}
const char *vk_vesta_version(void) { return ""; }
#else
#ifdef _WIN32
#include <windows.h>
#define VESTA_LIB L"amd_fidelityfx_vk.dll"
typedef HMODULE VestaLib;
#else
#include <dlfcn.h>
#include <limits.h>
#include <unistd.h>
#define VESTA_LIB_NAME "libamd_fidelityfx_vk.so"
typedef void *VestaLib;
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ffx_api_min.h"

#ifdef _WIN32
#define VESTA_LIB_NAME "amd_fidelityfx_vk.dll"
#endif
// The FidelityFX API of the FSR 3.1 SDK: the type id of its Vulkan backend create-context descriptor. The struct
// ffxCreateBackendVKDesc is the same bytes as the SDK 2.4 one (header + VkDevice, VkPhysicalDevice, GetDeviceProcAddr).
#define FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK_11 0x0000003u

static struct {
    VestaLib dll;
    PfnFfxCreateContext create;
    PfnFfxDestroyContext destroy;
    PfnFfxQuery query;
    PfnFfxDispatch dispatch;
    int tried, loaded, available, failed;
    VkDeviceContext dev;
    char version[64];
    ffxContext ctx;               // the live context, made for ow x oh
    uint32_t ow, oh;
} F;

int vk_vesta_wanted(void) { return vk_upscaler_engine() == UPSCALER_VESTA; }

static int dll_load(void) {
    if (F.tried) return F.loaded;
    F.tried = 1;
#ifdef _WIN32
    wchar_t path[MAX_PATH + 64];
    DWORD len = GetModuleFileNameW(NULL, path, MAX_PATH);
    while (len && path[len - 1] != L'\\') len--;
    path[len] = 0;
    wcscat(path, VESTA_LIB);
    // LOAD_WITH_ALTERED_SEARCH_PATH: the DLL's own imports resolve from the executable's folder
    F.dll = LoadLibraryExW(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!F.dll) {
        rt_log("vesta: cannot load amd_fidelityfx_vk.dll next to totk.exe (error %lu): the scene upscaler is off",
               GetLastError());
        return 0;
    }
#define VESTA_SYM(name) ((void *)GetProcAddress(F.dll, name))
#else
    char path[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", path, sizeof path - 64);
    if (n <= 0) return 0;
    path[n] = 0;
    char *slash = strrchr(path, '/');
    if (!slash) return 0;
    slash[1] = 0;
    snprintf(path + strlen(path), sizeof path - strlen(path), "%s", VESTA_LIB_NAME);
    F.dll = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!F.dll) {
        rt_log("vesta: cannot load %s next to totk (%s): the scene upscaler is off", VESTA_LIB_NAME, dlerror());
        return 0;
    }
#define VESTA_SYM(name) dlsym(F.dll, name)
#endif
    F.create = (PfnFfxCreateContext)VESTA_SYM("ffxCreateContext");
    F.destroy = (PfnFfxDestroyContext)VESTA_SYM("ffxDestroyContext");
    F.query = (PfnFfxQuery)VESTA_SYM("ffxQuery");
    F.dispatch = (PfnFfxDispatch)VESTA_SYM("ffxDispatch");
    if (!F.create || !F.destroy || !F.query || !F.dispatch) {
        rt_log("vesta: %s lacks the ffx-api entry points: the scene upscaler is off", VESTA_LIB_NAME);
        return 0;
    }
#undef VESTA_SYM
    return F.loaded = 1;
}

void vk_vesta_init(void) {
    if (!vk_vesta_wanted() || !dll_load()) return;
    const VkCtx *c = vk_ctx();
    F.dev = (VkDeviceContext){c->device, c->phys, vkGetDeviceProcAddr};
    uint64_t count = 8, ids[8] = {0};
    const char *names[8] = {0};
    struct ffxQueryDescGetVersions q = {.header = {FFX_API_QUERY_DESC_TYPE_GET_VERSIONS, NULL},
                                        .createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE, .device = &F.dev,
                                        .outputCount = &count, .versionIds = ids, .versionNames = names};
    ffxReturnCode_t r = F.query(NULL, &q.header);
    if (r != FFX_API_RETURN_OK || !count) {
        rt_log("vesta: the provider offers no upscaler for this device (query %u, %llu versions): the scene upscaler is off",
               (unsigned)r, (unsigned long long)count);
        return;
    }
    if (count > 8) count = 8;
    char list[256] = "";
    for (uint64_t i = 0; i < count; i++) {
        size_t used = strlen(list);
        snprintf(list + used, sizeof list - used, "%s%s", i ? ", " : "", names[i] ? names[i] : "?");
    }
    snprintf(F.version, sizeof F.version, "%s", names[0] ? names[0] : "VestaSR");
    F.available = 1;
    rt_log("vesta: upscaler versions for this device: %s; using %s", list, F.version);
}

int vk_vesta_tried(void) { return F.tried; }

int vk_vesta_available(void) { return F.available; }

const char *vk_vesta_version(void) { return F.available ? F.version : ""; }

// Messages from the upscaler (errors and warnings), in UTF-16; into the log as UTF-8.
static void on_message(uint32_t type, const wchar_t *msg) {
    char s[512];
#ifdef _WIN32
    if (!msg || !WideCharToMultiByte(CP_UTF8, 0, msg, -1, s, (int)sizeof s, NULL, NULL)) return;
#else
    if (!msg) return;
    size_t i = 0;
    for (; msg[i] && i + 1 < sizeof s; i++) s[i] = (char)(msg[i] >= 32 && msg[i] < 127 ? msg[i] : '?');
    s[i] = 0;
#endif
    rt_log("vesta: %s: %s", type == FFX_API_MESSAGE_TYPE_ERROR ? "error" : "warning", s);
}

// The descriptor chain must stay live as long as the context (ffx_api.h); one context at a time, kept here.
static struct ffxCreateBackendVKDesc keep_be;
static struct ffxCreateContextDescUpscale keep_cd;

// The context for an ow x oh output, any scene up to that size (DYNAMIC_RESOLUTION: the modes and the game's tiers
// change the scene without a new context), as vk_ffx.c create makes FSR 4's.
static int create(uint32_t ow, uint32_t oh) {
    keep_be = (struct ffxCreateBackendVKDesc){.header = {FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK_11, NULL},
                                               .deviceContext = F.dev};
    // Linear HDR scene light with the upscaler's own exposure; standard depth with a finite far plane, as FSR 3.1's
    uint32_t flags = FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE | FFX_UPSCALE_ENABLE_AUTO_EXPOSURE |
                     FFX_UPSCALE_ENABLE_DYNAMIC_RESOLUTION;
    keep_cd = (struct ffxCreateContextDescUpscale){.header = {FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE, &keep_be.header},
                                                   .flags = flags, .maxRenderSize = {ow, oh}, .maxUpscaleSize = {ow, oh},
                                                   .fpMessage = on_message};
    ffxContext ctx = NULL;
    ffxReturnCode_t r = F.create(&ctx, &keep_cd.header, NULL);
    if (r != FFX_API_RETURN_OK || !ctx) {
        rt_log("vesta: context creation failed (%u) at %ux%u: VestaSR off for this run", (unsigned)r, ow, oh);
        return 0;
    }
    struct ffxQueryGetProviderVersion pv = {.header = {FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION, NULL}};
    F.query(&ctx, &pv.header);
    rt_log("vesta: context up to %ux%u -> %ux%u with %s (flags %#x)", ow, oh, ow, oh,
           pv.versionName ? pv.versionName : F.version, flags);
    F.ctx = ctx, F.ow = ow, F.oh = oh;
    return 1;
}

static void destroy(void) {
    if (F.ctx) F.destroy(&F.ctx, NULL);
    F.ctx = NULL;
}

static uint32_t surface_format(VkFormat f) {
    switch (f) {
    case VK_FORMAT_B10G11R11_UFLOAT_PACK32: return FFX_API_SURFACE_FORMAT_R11G11B10_FLOAT;
    case VK_FORMAT_R16G16B16A16_SFLOAT: return FFX_API_SURFACE_FORMAT_R16G16B16A16_FLOAT;
    case VK_FORMAT_R16G16_SFLOAT: return FFX_API_SURFACE_FORMAT_R16G16_FLOAT;
    case VK_FORMAT_D32_SFLOAT: return FFX_API_SURFACE_FORMAT_R32_FLOAT;
    default: return FFX_API_SURFACE_FORMAT_UNKNOWN;
    }
}

// Every image of the scene upscaler stays in VK_IMAGE_LAYOUT_GENERAL: VestaSR's Vulkan backend maps GENERIC_READ and
// UNORDERED_ACCESS to GENERAL (vesta_vk.cpp vk_layout, default) and puts each resource back where it was given.
static struct FfxApiResource resource(const VkFfxImage *im, uint32_t usage, uint32_t state) {
    struct FfxApiResource r;
    memset(&r, 0, sizeof r);
    if (!im->image) return r;
    r.resource = (void *)im->image;
    r.description = (struct FfxApiResourceDescription){.type = FFX_API_RESOURCE_TYPE_TEXTURE2D,
                                                       .format = surface_format(im->format), .width = im->width,
                                                       .height = im->height, .depth = 1, .mipCount = 1, .usage = usage};
    r.state = state;
    return r;
}

int vk_vesta_dispatch(VkCommandBuffer cb, const VkFfxDispatch *d) {
    if (!F.available || F.failed) return 0;
    uint32_t ow = d->out.width, oh = d->out.height;
    if (!F.ctx || ow != F.ow || oh != F.oh) {
        if (F.ctx) {
            // what the old context recorded is queued or submitted; the idle wait needs every queue's lock, since the
            // present thread and upload batches submit meanwhile
            vk_queue_lock();
            vkDeviceWaitIdle(vk_ctx()->device);
            vk_queue_unlock();
            destroy();
        }
        if (!create(ow, oh)) return F.failed = 1, 0;
    }
    if (d->color.width > F.ow || d->color.height > F.oh) {
        rt_log("vesta: a %ux%u scene is larger than the %ux%u output: VestaSR off for this run", d->color.width,
               d->color.height, F.ow, F.oh);
        return F.failed = 1, 0;
    }
    // VestaSR rings its descriptor sets 64 frames deep (vesta_vk.cpp kRing), more than the frames in flight, so no
    // wait on the fence is needed as FSR 4's SDK rings do.
    struct ffxDispatchDescUpscale u;
    memset(&u, 0, sizeof u);
    u.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
    u.commandList = (void *)cb;
    u.color = resource(&d->color, FFX_API_RESOURCE_USAGE_READ_ONLY, FFX_API_RESOURCE_STATE_GENERIC_READ);
    u.depth = resource(&d->depth, FFX_API_RESOURCE_USAGE_DEPTHTARGET, FFX_API_RESOURCE_STATE_GENERIC_READ);
    u.motionVectors = resource(&d->mv, FFX_API_RESOURCE_USAGE_READ_ONLY, FFX_API_RESOURCE_STATE_GENERIC_READ);
    u.output = resource(&d->out, FFX_API_RESOURCE_USAGE_UAV, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
    // (no reactive or transparency mask: FSR 3.1 gets none either)
    u.jitterOffset = (struct FfxApiFloatCoords2D){d->jx, d->jy};
    u.motionVectorScale = (struct FfxApiFloatCoords2D){1.0f, 1.0f};   // render pixels already
    u.renderSize = (struct FfxApiDimensions2D){d->color.width, d->color.height};
    u.upscaleSize = (struct FfxApiDimensions2D){ow, oh};
    u.enableSharpening = d->sharpness > 0;
    u.sharpness = d->sharpness > 1.0f ? 1.0f : d->sharpness;
    u.frameTimeDelta = d->dt_ms;
    u.preExposure = 1.0f;
    u.reset = d->reset != 0;
    u.cameraNear = d->cam_near;
    u.cameraFar = d->cam_far;
    u.cameraFovAngleVertical = d->fov_y;
    u.viewSpaceToMetersFactor = 1.0f;   // TotK's world units are metres
    ffxReturnCode_t r = F.dispatch(&F.ctx, &u.header);
    if (r != FFX_API_RETURN_OK) {
        rt_log("vesta: dispatch failed (%u) at %ux%u -> %ux%u: VestaSR off for this run", (unsigned)r,
               d->color.width, d->color.height, ow, oh);
        return F.failed = 1, 0;
    }
    return 1;
}

void vk_vesta_release(void) {
    const VkCtx *c = vk_ctx();
    if (!F.ctx || !c || !c->device) return;
    vk_queue_lock();
    vkDeviceWaitIdle(c->device);
    vk_queue_unlock();
    destroy();
}
#endif
