// AMD FSR 4 for the scene upscaler (vk_ffx.h). The FSR SDK 2.4 ships its Vulkan effects as signed DLLs behind a
// loader: amd_fidelityfx_loader_vk.dll exports the ffx-api entry points and finds the effect DLL
// (amd_fidelityfx_upscaler_vk.dll) next to itself. Both are loaded from the executable's folder at run time; no SDK
// code is compiled in, only the descriptor layouts of ffx_api_min.h.
//
// The upscaler DLL offers several versions (FSR 4.x, FSR 3.1.x) and decides by itself which ones a device can run:
// vk_ffx_init lists them and pins the newest 4.x. A device the DLL offers no FSR 4 for runs without the upscaler (the
// log and the menu say so): FSR 3.1 is scene_upscaler = fsr3, built from the SDK 1.1.4 sources (vk_fsr3.cpp), not a
// fallback of this DLL. Every context is created with the pinned version (ffxOverrideVersion).
//
// What FSR 4 gets is what FSR 3.1 gets (vk_dlaa.c fsr_evaluate): the R11G11B10F light target as linear HDR colour, the
// D32F scene depth (standard direction, the far plane finite), motion vectors at the render size in render pixels
// pointing from this frame's position to last frame's without the jitter (motionVectorScale 1), the jitter the scene
// was drawn with, the camera's planes and field of view. That is FSR's own convention: its guide derives the
// projection offset as (2 jx / w, -2 jy / h), which moves the picture by (jx, jy) window pixels with y down, the way
// vk_dlaa_viewport moves the viewport. The exposure is FSR's own (AUTO_EXPOSURE), as codexx-dev's pull request #1245
// ran it on an RX 9070 XT.
#include "vk_ffx.h"

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"

#ifdef _WIN32
#include <windows.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ffx_api_min.h"

#define FFX_LOADER L"amd_fidelityfx_loader_vk.dll"
#define FFX_MAX_VERSIONS 16
// The SDK's Vulkan backend writes a dispatch's descriptor sets and constants into rings this deep and frees the views
// of the dispatch that many back without knowing the GPU (FFX_MAX_QUEUED_FRAMES in the SDK's ffx_types.h, as
// vk_fsr3.cpp wait_ring reads it for SDK 1.1.4).
#define FFX_QUEUED 4

// Linux: AMD ships no library, so this loads fsr4-vk's amd_fidelityfx_upscaler_vk.so, which exports the ffx-api entry
// points itself (no loader) and differs from AMD's DLLs in three ways handled below.
// It reads the device from the SDK's older backend descriptor (create), it wants VK_EXT_descriptor_buffer on the
// device (vk_ffx_device_exts), and it takes its inputs in SHADER_READ_ONLY_OPTIMAL as COMPUTE_READ (vk_ffx_dispatch)
#define FFX_SO "amd_fidelityfx_upscaler_vk.so"

static struct {
#ifdef _WIN32
    HMODULE dll;
#else
    void *dll;
#endif
    PfnFfxCreateContext create;
    PfnFfxDestroyContext destroy;
    PfnFfxQuery query;
    PfnFfxDispatch dispatch;
    int tried, loaded, available, failed;
    uint32_t uncached_types;
    int alloc_failed;
    VkDeviceContext dev;
    uint64_t version_id;
    char version[48];
    ffxContext ctx;               // the live context, made for ow x oh
    uint32_t ow, oh, last_ow, last_oh;
    uint64_t ring[FFX_QUEUED], n, waits;   // the fences of the last dispatches (wait_ring)
} F;

int vk_ffx_wanted(void) { return vk_upscaler_engine() == UPSCALER_FSR4; }

#ifndef _WIN32
int vk_ffx_so_path(char *out, size_t cap) {
    const char *env = getenv("TOTK_FSR4_LIB");
    if (env && *env) return snprintf(out, cap, "%s", env) < (int)cap && plat_file_exists(out);
    char exe[1024];
    if (!plat_exe_path(exe, sizeof exe)) return 0;
    char *last = plat_last_sep(exe);
    if (!last) return 0;
    return snprintf(out, cap, "%.*s/" FFX_SO, (int)(last - exe), exe) < (int)cap && plat_file_exists(out);
}

static int loader_load(void) {
    if (F.tried) return F.loaded;
    F.tried = 1;
    char path[1024 + 48], why[256];
    if (!vk_ffx_so_path(path, sizeof path)) {
        rt_log("fsr4: no " FFX_SO " next to totk (or at TOTK_FSR4_LIB): the scene upscaler is off");
        return 0;
    }
    F.dll = plat_lib_open(path);
    if (!F.dll) {
        plat_lib_error(why, sizeof why);
        rt_log("fsr4: cannot load %s (%s): the scene upscaler is off", path, why);
        return 0;
    }
    F.create = (PfnFfxCreateContext)plat_lib_sym(F.dll, "ffxCreateContext");
    F.destroy = (PfnFfxDestroyContext)plat_lib_sym(F.dll, "ffxDestroyContext");
    F.query = (PfnFfxQuery)plat_lib_sym(F.dll, "ffxQuery");
    F.dispatch = (PfnFfxDispatch)plat_lib_sym(F.dll, "ffxDispatch");
    if (!F.create || !F.destroy || !F.query || !F.dispatch) {
        rt_log("fsr4: %s lacks the ffx-api entry points: the scene upscaler is off", path);
        return 0;
    }
    rt_log("fsr4: loaded %s", path);
    return F.loaded = 1;
}
#else
static int loader_load(void) {
    if (F.tried) return F.loaded;
    F.tried = 1;
    wchar_t path[MAX_PATH + 64];
    DWORD len = GetModuleFileNameW(NULL, path, MAX_PATH);
    while (len && path[len - 1] != L'\\') len--;
    path[len] = 0;
    wcscat(path, FFX_LOADER);
    // LOAD_WITH_ALTERED_SEARCH_PATH: the loader's own imports and the effect DLL resolve from the executable's folder
    F.dll = LoadLibraryExW(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!F.dll) {
        rt_log("fsr4: cannot load amd_fidelityfx_loader_vk.dll next to totk.exe (error %lu): the scene upscaler is off",
               GetLastError());
        return 0;
    }
    F.create = (PfnFfxCreateContext)(void *)GetProcAddress(F.dll, "ffxCreateContext");
    F.destroy = (PfnFfxDestroyContext)(void *)GetProcAddress(F.dll, "ffxDestroyContext");
    F.query = (PfnFfxQuery)(void *)GetProcAddress(F.dll, "ffxQuery");
    F.dispatch = (PfnFfxDispatch)(void *)GetProcAddress(F.dll, "ffxDispatch");
    if (!F.create || !F.destroy || !F.query || !F.dispatch) {
        rt_log("fsr4: amd_fidelityfx_loader_vk.dll lacks the ffx-api entry points: the scene upscaler is off");
        return 0;
    }
    return F.loaded = 1;
}
#endif

static int has(const VkExtensionProperties *have, uint32_t nhave, const char *name) {
    for (uint32_t i = 0; i < nhave; i++)
        if (!strcmp(have[i].extensionName, name)) return 1;
    return 0;
}

static void add(const VkExtensionProperties *have, uint32_t nhave, const char **ext, uint32_t *n, uint32_t max,
                const char *name) {
    for (uint32_t i = 0; i < *n; i++)
        if (!strcmp(ext[i], name)) return;
    if (has(have, nhave, name) && *n < max) ext[(*n)++] = name;
}

// The extensions the FSR SDK's own sample enables for its effects (Cauldron2 device_vk.cpp): cooperative matrix and
// 8-bit floats for FSR 4's network where the device has them. The rest it uses (16-bit floats and storage, integer
// dot products, subgroup size control) is core Vulkan 1.3, which vk_device.c enables as far as the driver reports it.
void vk_ffx_device_exts(const VkExtensionProperties *have, uint32_t nhave, const char **ext, uint32_t *n, uint32_t max) {
    if (!vk_ffx_wanted()) return;
    add(have, nhave, ext, n, max, VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME);
#ifdef VK_EXT_SHADER_FLOAT8_EXTENSION_NAME
    add(have, nhave, ext, n, max, VK_EXT_SHADER_FLOAT8_EXTENSION_NAME);
#endif
#ifndef _WIN32
    char path[1024 + 48];
    if (vk_ffx_so_path(path, sizeof path)) add(have, nhave, ext, n, max, VK_EXT_DESCRIPTOR_BUFFER_EXTENSION_NAME);
#endif
}

static PFN_vkGetImageMemoryRequirements real_img_reqs;
static PFN_vkGetBufferMemoryRequirements real_buf_reqs;
static PFN_vkGetImageMemoryRequirements2 real_img_reqs2;
static PFN_vkGetBufferMemoryRequirements2 real_buf_reqs2;
static PFN_vkGetDeviceImageMemoryRequirements real_dev_img_reqs;
static PFN_vkGetDeviceBufferMemoryRequirements real_dev_buf_reqs;

// AMD's FSR 4 backend does not check whether its vkAllocateMemory calls succeeded before returning a context.
static VKAPI_ATTR VkResult VKAPI_CALL wrap_allocate_memory(VkDevice dev, const VkMemoryAllocateInfo *ai,
                                                           const VkAllocationCallbacks *a, VkDeviceMemory *out) {
    VkResult r = vkAllocateMemory(dev, ai, a, out);
    if (r != VK_SUCCESS) {
        if (__atomic_fetch_add(&F.alloc_failed, 1, __ATOMIC_RELAXED) < 8)
            rt_log("fsr4: vkAllocateMemory failed (%d) for %llu bytes of type %u", (int)r,
                   (unsigned long long)(ai ? ai->allocationSize : 0), ai ? ai->memoryTypeIndex : 0);
    }
    return r;
}

// Mask out AMD device-coherent (uncached) memory types when other types remain, avoiding slow GPU reads.
static void cached_only(VkMemoryRequirements *r) {
    uint32_t left = r->memoryTypeBits & ~F.uncached_types;
    if (left != r->memoryTypeBits && left != 0) {
        static volatile int32_t logged;
        if (!__atomic_exchange_n(&logged, 1, __ATOMIC_RELAXED))
            rt_log("fsr4: masking uncached AMD device-coherent memory types (%#x of %#x)",
                   r->memoryTypeBits & F.uncached_types, r->memoryTypeBits);
        r->memoryTypeBits = left;
    }
}

static VKAPI_ATTR void VKAPI_CALL wrap_img_reqs(VkDevice dev, VkImage img, VkMemoryRequirements *r) {
    real_img_reqs(dev, img, r);
    cached_only(r);
}

static VKAPI_ATTR void VKAPI_CALL wrap_buf_reqs(VkDevice dev, VkBuffer buf, VkMemoryRequirements *r) {
    real_buf_reqs(dev, buf, r);
    cached_only(r);
}

static VKAPI_ATTR void VKAPI_CALL wrap_img_reqs2(VkDevice dev, const VkImageMemoryRequirementsInfo2 *info,
                                                 VkMemoryRequirements2 *r) {
    real_img_reqs2(dev, info, r);
    cached_only(&r->memoryRequirements);
}

static VKAPI_ATTR void VKAPI_CALL wrap_buf_reqs2(VkDevice dev, const VkBufferMemoryRequirementsInfo2 *info,
                                                 VkMemoryRequirements2 *r) {
    real_buf_reqs2(dev, info, r);
    cached_only(&r->memoryRequirements);
}

static VKAPI_ATTR void VKAPI_CALL wrap_dev_img_reqs(VkDevice dev, const VkDeviceImageMemoryRequirements *info,
                                                    VkMemoryRequirements2 *r) {
    real_dev_img_reqs(dev, info, r);
    cached_only(&r->memoryRequirements);
}

static VKAPI_ATTR void VKAPI_CALL wrap_dev_buf_reqs(VkDevice dev, const VkDeviceBufferMemoryRequirements *info,
                                                    VkMemoryRequirements2 *r) {
    real_dev_buf_reqs(dev, info, r);
    cached_only(&r->memoryRequirements);
}

static PFN_vkVoidFunction memory_reqs(const char *name, PFN_vkVoidFunction f) {
    if (!strcmp(name, "vkGetImageMemoryRequirements") || !strcmp(name, "vkGetImageMemoryRequirementsKHR")) {
        real_img_reqs = (PFN_vkGetImageMemoryRequirements)f;
        return (PFN_vkVoidFunction)wrap_img_reqs;
    }
    if (!strcmp(name, "vkGetBufferMemoryRequirements") || !strcmp(name, "vkGetBufferMemoryRequirementsKHR")) {
        real_buf_reqs = (PFN_vkGetBufferMemoryRequirements)f;
        return (PFN_vkVoidFunction)wrap_buf_reqs;
    }
    if (!strcmp(name, "vkGetImageMemoryRequirements2") || !strcmp(name, "vkGetImageMemoryRequirements2KHR")) {
        real_img_reqs2 = (PFN_vkGetImageMemoryRequirements2)f;
        return (PFN_vkVoidFunction)wrap_img_reqs2;
    }
    if (!strcmp(name, "vkGetBufferMemoryRequirements2") || !strcmp(name, "vkGetBufferMemoryRequirements2KHR")) {
        real_buf_reqs2 = (PFN_vkGetBufferMemoryRequirements2)f;
        return (PFN_vkVoidFunction)wrap_buf_reqs2;
    }
    if (!strcmp(name, "vkGetDeviceImageMemoryRequirements") || !strcmp(name, "vkGetDeviceImageMemoryRequirementsKHR")) {
        real_dev_img_reqs = (PFN_vkGetDeviceImageMemoryRequirements)f;
        return (PFN_vkVoidFunction)wrap_dev_img_reqs;
    }
    if (!strcmp(name, "vkGetDeviceBufferMemoryRequirements") || !strcmp(name, "vkGetDeviceBufferMemoryRequirementsKHR")) {
        real_dev_buf_reqs = (PFN_vkGetDeviceBufferMemoryRequirements)f;
        return (PFN_vkVoidFunction)wrap_dev_buf_reqs;
    }
    return f;
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL device_proc(VkDevice dev, const char *name) {
    PFN_vkVoidFunction f = vkGetDeviceProcAddr(dev, name);
    if (f && !strcmp(name, "vkAllocateMemory")) return (PFN_vkVoidFunction)wrap_allocate_memory;
    if (!f) {
        size_t len = strlen(name);
        if (len > 3 && len < 128 && !strcmp(name + len - 3, "KHR")) {
            char core[128];
            memcpy(core, name, len - 3);
            core[len - 3] = '\0';
            f = vkGetDeviceProcAddr(dev, core);
        }
    }
    return f && F.uncached_types ? memory_reqs(name, f) : f;
}

void vk_ffx_init(void) {
    if (!vk_ffx_wanted() || !loader_load()) return;
    const VkCtx *c = vk_ctx();
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(c->phys, &mp);
    F.uncached_types = 0;
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
        if (mp.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_COHERENT_BIT_AMD)
            F.uncached_types |= 1u << i;
    F.dev = (VkDeviceContext){c->device, c->phys, device_proc};
    uint64_t count = FFX_MAX_VERSIONS, ids[FFX_MAX_VERSIONS] = {0};
    const char *names[FFX_MAX_VERSIONS] = {0};
    struct ffxQueryDescGetVersions q = {.header = {FFX_API_QUERY_DESC_TYPE_GET_VERSIONS, NULL},
                                        .createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE, .device = &F.dev,
                                        .outputCount = &count, .versionIds = ids, .versionNames = names};
    ffxReturnCode_t r = F.query(NULL, &q.header);
    if (r != FFX_API_RETURN_OK || !count) {
        rt_log("fsr4: no upscaler for this device (query %u, %llu versions; is amd_fidelityfx_upscaler_vk.dll next to "
               "totk.exe?): the scene upscaler is off", (unsigned)r, (unsigned long long)count);
        return;
    }
    if (count > FFX_MAX_VERSIONS) count = FFX_MAX_VERSIONS;
    char list[256] = "";
    // The newest 4.x the DLL offers for this device; the DLL leaves FSR 4 out for GPUs it does not run on
    int best = -1, best_minor = 0, best_patch = 0;
    for (uint64_t i = 0; i < count; i++) {
        const char *nm = names[i] ? names[i] : "?";
        size_t used = strlen(list);
        snprintf(list + used, sizeof list - used, "%s%s", i ? ", " : "", nm);
        int ma = 0, mi = 0, pa = 0;
        if (sscanf(nm, "%d.%d.%d", &ma, &mi, &pa) < 1 || ma != 4) continue;
        if (best < 0 || mi > best_minor || (mi == best_minor && pa > best_patch))
            best = (int)i, best_minor = mi, best_patch = pa;
    }
    if (best < 0) {
        rt_log("fsr4: the FSR libraries offer %s for this device, no FSR 4: the scene upscaler is off", list);
        return;
    }
    F.version_id = ids[best];
    snprintf(F.version, sizeof F.version, "FSR %s", names[best]);
    F.available = 1;
    rt_log("fsr4: upscaler versions for this device: %s; using %s", list, F.version);
}

int vk_ffx_tried(void) { return F.tried; }

int vk_ffx_available(void) { return vk_ffx_wanted() && F.available; }

const char *vk_ffx_version(void) { return F.available ? F.version : ""; }

// Messages from the upscaler (errors and warnings), in UTF-16; into the log as UTF-8.
static void on_message(uint32_t type, const wchar_t *msg) {
    char s[512];
#ifdef _WIN32
    if (!msg || !WideCharToMultiByte(CP_UTF8, 0, msg, -1, s, (int)sizeof s, NULL, NULL)) return;
#else
    if (!msg) return;
    size_t i = 0;
    for (; msg[i] && i < sizeof s - 1; i++) s[i] = msg[i] < 0x80 ? (char)msg[i] : '?';   // fsr4-vk widens ASCII text
    s[i] = 0;
#endif
    rt_log("fsr4: %s: %s", type == FFX_API_MESSAGE_TYPE_ERROR ? "error" : "warning", s);
}

// The context for an ow x oh output, any scene up to that size (DYNAMIC_RESOLUTION: the modes and the game's tiers
// change the scene without a new context), as vk_fsr3.cpp create makes FSR 3.1's.
static int create(uint32_t ow, uint32_t oh) {
    struct ffxOverrideVersion ov = {.header = {FFX_API_DESC_TYPE_OVERRIDE_VERSION, NULL}, .versionId = F.version_id};
#ifndef _WIN32
    struct ffxCreateBackendVKDesc old_be = {
        .header = {FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK_DEPRECATED, NULL}, .deviceContext = F.dev};
    ov.header.pNext = &old_be.header;
#endif
    struct ffxCreateContextDescUpscaleVersion ver = {
        .header = {FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION, &ov.header}, .version = FFX_UPSCALER_VERSION};
    struct ffxCreateBackendVKDesc be = {.header = {FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK, &ver.header},
                                        .deviceContext = F.dev};
    // Linear HDR scene light with the upscaler's own exposure; standard depth with a finite far plane, as FSR 3.1's
    uint32_t flags = FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE | FFX_UPSCALE_ENABLE_AUTO_EXPOSURE |
                     FFX_UPSCALE_ENABLE_DYNAMIC_RESOLUTION;
    if (rt_knob("FSR4_DEBUG", "0")) flags |= FFX_UPSCALE_ENABLE_DEBUG_CHECKING;   // TOTK_FSR4_DEBUG=1: API checks
    struct ffxCreateContextDescUpscale cd = {.header = {FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE, &be.header},
                                             .flags = flags, .maxRenderSize = {ow, oh}, .maxUpscaleSize = {ow, oh},
                                             .fpMessage = on_message};
    ffxContext ctx = NULL;
    __atomic_store_n(&F.alloc_failed, 0, __ATOMIC_RELAXED);
    ffxReturnCode_t r = F.create(&ctx, &cd.header, NULL);
    if (r != FFX_API_RETURN_OK || !ctx) {
        rt_log("fsr4: context creation failed (%u) at %ux%u: FSR 4 off for this run", (unsigned)r, ow, oh);
        return 0;
    }
    int failed = __atomic_load_n(&F.alloc_failed, __ATOMIC_RELAXED);
    if (failed) {
        rt_log("fsr4: context at %ux%u created with %d failed allocation(s): destroying and disabling FSR 4",
               ow, oh, failed);
        F.destroy(&ctx, NULL);
        return 0;
    }
    struct ffxQueryGetProviderVersion pv = {.header = {FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION, NULL}};
    F.query(&ctx, &pv.header);
    rt_log("fsr4: context up to %ux%u -> %ux%u with %s (flags %#x)", ow, oh, ow, oh,
           pv.versionName ? pv.versionName : F.version, flags);
    F.ctx = ctx, F.ow = ow, F.oh = oh, F.n = 0;
    memset(F.ring, 0, sizeof F.ring);
    return 1;
}

static void destroy(void) {
    if (F.ctx) F.destroy(&F.ctx, NULL);
    F.ctx = NULL;
    F.last_ow = F.last_oh = 0;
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

// Every image of the scene upscaler stays in VK_IMAGE_LAYOUT_GENERAL: GENERIC_READ and UNORDERED_ACCESS are the
// states the Vulkan backend maps to that layout (ffx_vk.cpp getVKImageLayoutFromResourceState), and it puts each
// resource back into the state it was given at the end of the dispatch.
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

#ifndef _WIN32
#define FFX_READ_STATE FFX_API_RESOURCE_STATE_COMPUTE_READ

static void input_layouts(VkCommandBuffer cb, const VkFfxDispatch *d, VkImageLayout from, VkImageLayout to) {
    const VkFfxImage *in[3] = {&d->color, &d->depth, &d->mv};
    VkImageMemoryBarrier2 b[3];
    for (int i = 0; i < 3; i++)
        b[i] = (VkImageMemoryBarrier2){
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            .srcAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
            .oldLayout = from, .newLayout = to,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = in[i]->image,
            .subresourceRange = {i == 1 ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 3,
                           .pImageMemoryBarriers = b};
    vkCmdPipelineBarrier2(cb, &di);
}
#else
#define FFX_READ_STATE FFX_API_RESOURCE_STATE_GENERIC_READ
#endif

// With the game's two or three frames in flight the dispatch FFX_QUEUED - 1 back is long done; should it not be, its
// submission is waited for here (counted), as vk_fsr3.cpp wait_ring does for FSR 3.1.
static int wait_ring(uint64_t fence) {
    if (F.n >= FFX_QUEUED - 1) {
        uint64_t back = F.ring[(F.n + 1) % FFX_QUEUED];
        if (back && vk_sync_fence_done() < back) {
            if (!F.waits++) rt_log("fsr4: waiting for the submission of a dispatch %d back (more frames in flight than "
                                   "the SDK's rings hold)", FFX_QUEUED - 1);
            if (!vk_sync_fence_wait(back, 2000000000ull)) {   // stuck or lost: the SDK would destroy views it reads
                rt_log("fsr4: the submission %llu of a dispatch %d back is not done after 2 s: FSR 4 off for this run",
                       (unsigned long long)back, FFX_QUEUED - 1);
                return 0;
            }
        }
    }
    F.ring[F.n % FFX_QUEUED] = fence;
    return 1;
}

int vk_ffx_dispatch(VkCommandBuffer cb, const VkFfxDispatch *d) {
    if (!F.available || F.failed) return 0;
    uint32_t ow = d->out.width, oh = d->out.height;
    // Keep the context when output shrinks; grow to max when larger.
    if (!F.ctx || ow > F.ow || oh > F.oh) {
        uint32_t mow = F.ctx && F.ow > ow ? F.ow : ow;
        uint32_t moh = F.ctx && F.oh > oh ? F.oh : oh;
        if (F.ctx) {
            // what the old context recorded is queued or submitted; the idle wait needs every queue's lock, since the
            // present thread and upload batches submit meanwhile
            vk_queue_lock();
            vkDeviceWaitIdle(vk_ctx()->device);
            vk_queue_unlock();
            destroy();
        }
        if (!create(mow, moh)) return F.failed = 1, 0;
    }
    // Output dimension change invalidates upscaler history; DRS render-size changes keep it.
    int resized = F.last_ow && (ow != F.last_ow || oh != F.last_oh);
    F.last_ow = ow, F.last_oh = oh;
    if (d->color.width > ow || d->color.height > oh) {
        rt_log("fsr4: a %ux%u scene is larger than the %ux%u output: FSR 4 off for this run", d->color.width,
               d->color.height, ow, oh);
        return F.failed = 1, 0;
    }
    if (!wait_ring(d->fence)) return F.failed = 1, 0;
    struct ffxDispatchDescUpscale u;
    memset(&u, 0, sizeof u);
    u.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
    u.commandList = (void *)cb;
    u.color = resource(&d->color, FFX_API_RESOURCE_USAGE_READ_ONLY, FFX_READ_STATE);
    u.depth = resource(&d->depth, FFX_API_RESOURCE_USAGE_DEPTHTARGET, FFX_READ_STATE);
    u.motionVectors = resource(&d->mv, FFX_API_RESOURCE_USAGE_READ_ONLY, FFX_READ_STATE);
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
    u.reset = d->reset != 0 || resized;
    u.cameraNear = d->cam_near;
    u.cameraFar = d->cam_far;
    u.cameraFovAngleVertical = d->fov_y;
    u.viewSpaceToMetersFactor = 1.0f;   // TotK's world units are metres
#ifndef _WIN32
    input_layouts(cb, d, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
#endif
    ffxReturnCode_t r = F.dispatch(&F.ctx, &u.header);
#ifndef _WIN32
    input_layouts(cb, d, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
#endif
    F.n++;
    if (r != FFX_API_RETURN_OK) {
        rt_log("fsr4: dispatch failed (%u) at %ux%u -> %ux%u: FSR 4 off for this run", (unsigned)r, d->color.width,
               d->color.height, ow, oh);
        return F.failed = 1, 0;
    }
    return 1;
}

void vk_ffx_release(void) {
    const VkCtx *c = vk_ctx();
    if (!F.ctx || !c || !c->device) return;
    vk_queue_lock();
    vkDeviceWaitIdle(c->device);
    vk_queue_unlock();
    if (F.waits) rt_log("fsr4: %llu dispatches waited for an earlier one's submission", (unsigned long long)F.waits);
    destroy();
}
