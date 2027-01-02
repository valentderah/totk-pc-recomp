// Vulkan instance, physical device choice, logical device, VMA, timeline semaphore and the validation messenger.
// Ported from LAS Recomp, runtime/nvn/vulkan/device.c:33-330
// (https://github.com/peiikai/LASRecomp @ da35b83a9611d046a9a681aae668d7085954d37f, MIT, Copyright (c) 2026 Peiikai),
// without SDL. The VMA implementation is runtime/vk_vma.cpp (VMA is C++ only).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "loadwin.h"
#include "memx.h"
#include "nvn_api.h"
#include "ui_text.h"
#include "vk.h"
#include "vk_present_features.h"
#include "platform/platform.h"
#include "vk_dlaa.h"
#include "vk_fg.h"
#include "vk_ffx.h"
#include "vk_xess.h"
#include "vk_fsr3.h"

static VkCtx g_vk;
static int g_ready;
static PlatMutex g_lock = PLAT_MUTEX_INIT;

// ---- GPU address map for device faults
// VK_EXT_device_address_binding_report: the driver reports each bind and unbind of an object's GPU virtual range through
// the debug messenger. The newest AB_N events stay in a ring written without a lock (one atomic add each), so a device
// fault names the object behind its address and whether it was unbound before the fault, which is memory freed while
// a submission still used it. One event per image, buffer or memory block made or freed, none per draw.
// Off by default; TOTK_ADDR_REPORT=1 turns it on for a run that chases a device fault. Our callback is cheap, but with
// the feature on AMD's Windows driver (26.10.1) tracks every bound range in a chained hash map it searches on nearly
// every recorded command: the chains grow as textures stream in and out, and recording a submission cost 3-4 times
// more after minutes of play in a busy area (#1174).
#define AB_N (1u << 15)
typedef struct { uint64_t seq, base, size, handle, issued, done; int32_t type; uint32_t unbind; } AbEvent;
static AbEvent *ab_ring;
static uint64_t ab_head;
static int ab_want;   // the instance has the messenger for it (create_instance)

static void ab_record(const VkDebugUtilsMessengerCallbackDataEXT *d) {
    const VkDeviceAddressBindingCallbackDataEXT *b = NULL;
    for (const VkBaseInStructure *p = d->pNext; p; p = p->pNext)
        if (p->sType == VK_STRUCTURE_TYPE_DEVICE_ADDRESS_BINDING_CALLBACK_DATA_EXT) b = (const void *)p;
    if (!b || !ab_ring) return;
    uint64_t i = __atomic_fetch_add(&ab_head, 1, __ATOMIC_RELAXED);
    AbEvent *e = &ab_ring[i & (AB_N - 1)];
    __atomic_store_n(&e->seq, 0, __ATOMIC_RELAXED);
    e->base = b->baseAddress, e->size = b->size;
    e->handle = d->objectCount ? d->pObjects[0].objectHandle : 0;
    e->type = d->objectCount ? (int32_t)d->pObjects[0].objectType : 0;
    e->unbind = b->bindingType == VK_DEVICE_ADDRESS_BINDING_TYPE_UNBIND_EXT;
    e->issued = vk_sync_issued(), e->done = vk_sync_fence_done();
    __atomic_store_n(&e->seq, i + 1, __ATOMIC_RELEASE);
}

static const char *ab_type_name(int32_t t, char *buf, size_t n) {
    switch (t) {
    case VK_OBJECT_TYPE_IMAGE: return "image";
    case VK_OBJECT_TYPE_BUFFER: return "buffer";
    case VK_OBJECT_TYPE_DEVICE_MEMORY: return "memory";
    default: snprintf(buf, n, "object type %d", (int)t); return buf;
    }
}

// The newest events whose range meets the precision-aligned range around a fault address, newest first.
static void ab_report(uint64_t addr, uint64_t precision) {
    if (!ab_ring) return;
    uint64_t lo = precision > 1 ? addr & ~(precision - 1) : addr, hi = lo + (precision > 1 ? precision : 1);
    uint64_t head = __atomic_load_n(&ab_head, __ATOMIC_ACQUIRE), n = head < AB_N ? head : AB_N;
    int found = 0;
    for (uint64_t k = 1; k <= n && found < 6; k++) {
        const AbEvent *e = &ab_ring[(head - k) & (AB_N - 1)];
        if (__atomic_load_n(&e->seq, __ATOMIC_ACQUIRE) != head - k + 1) continue;
        if (e->base >= hi || e->base + e->size <= lo) continue;
        found++;
        char tn[32];
        rt_log("vk: fault address %#llx: %s %#llx [%#llx, +%#llx] %s %llu address events before the fault, "
               "submitted %llu, done %llu", (unsigned long long)addr, ab_type_name(e->type, tn, sizeof tn),(unsigned long long)e->handle,
               (unsigned long long)e->base, (unsigned long long)e->size, e->unbind ? "unbound" : "bound",
               (unsigned long long)k, (unsigned long long)e->issued, (unsigned long long)e->done);
    }
    if (!found) rt_log("vk: fault address %#llx: no binding in the last %llu address events", (unsigned long long)addr,
                       (unsigned long long)n);
}

static VKAPI_ATTR VkBool32 VKAPI_CALL debug_cb(VkDebugUtilsMessageSeverityFlagBitsEXT sev, VkDebugUtilsMessageTypeFlagsEXT type,
                                               const VkDebugUtilsMessengerCallbackDataEXT *d, void *user) {
    (void)user;
    if (type & VK_DEBUG_UTILS_MESSAGE_TYPE_DEVICE_ADDRESS_BINDING_BIT_EXT) { ab_record(d); return VK_FALSE; }
    if (sev < VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) return VK_FALSE;   // info, asked for the address events
    int err = (sev & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) != 0;
    if (err) plat_inc32(&g_vk.validation_errors);
    static volatile int32_t logged;
    if (plat_inc32(&logged) <= 500) rt_log("vk validation %s: %s", err ? "error" : "warning", d->pMessage);
    return VK_FALSE;
}

static int has_ext(const VkExtensionProperties *e, uint32_t n, const char *name) {
    for (uint32_t i = 0; i < n; i++) if (!strcmp(e[i].extensionName, name)) return 1;
    return 0;
}

static int layer_present(const char *name) {
    uint32_t n = 0;
    vkEnumerateInstanceLayerProperties(&n, NULL);
    VkLayerProperties *l = calloc(n ? n : 1, sizeof *l);
    vkEnumerateInstanceLayerProperties(&n, l);
    int found = 0;
    for (uint32_t i = 0; i < n; i++) if (!strcmp(l[i].layerName, name)) found = 1;
    free(l);
    return found;
}

static int instance_ext_present(const char *name) {
    uint32_t n = 0;
    vkEnumerateInstanceExtensionProperties(NULL, &n, NULL);
    VkExtensionProperties *e = calloc(n ? n : 1, sizeof *e);
    vkEnumerateInstanceExtensionProperties(NULL, &n, e);
    int found = 0;
    for (uint32_t i = 0; i < n; i++) if (!strcmp(e[i].extensionName, name)) found = 1;
    free(e);
    return found;
}

// Mesa's drivers (RADV on Linux and the Steam Deck) keep a shader cache of their own beside our pipeline cache, by
// default in ~/.cache and up to 1 GB: about 35 MB in a minute of the title screen. A Deck's /home is small and the game
// usually sits on the SD card, so unless MESA_SHADER_CACHE_DIR names a folder, it goes to mesa-cache beside the exe.
static void mesa_cache_beside_exe(void) {
    char dir[PLAT_PATH_MAX * 2];
    if (plat_getenv("MESA_SHADER_CACHE_DIR", dir, sizeof dir)) return;
    int len = plat_exe_path(dir, sizeof dir - 16);
    char *cut = len ? plat_last_sep(dir) : NULL;
    if (!cut) return;
    strcpy(cut + 1, "mesa-cache");
    plat_setenv("MESA_SHADER_CACHE_DIR", dir);
}

// The probes read the count after teardown. Keep any gap in coverage across the same device lifetimes.
static const char *validation_gap;

void vk_validation_summary(char out[64], long errors) {
    if (!errors && validation_gap) snprintf(out, 64, "%s", validation_gap);
    else snprintf(out, 64, "%ld validation errors", errors);
}

// vkBasalt can abort during first swapchain creation on Steam Deck / Linux when loaded globally through
// ENABLE_VKBASALT=1 or an implicit layer config. The game has its own sharpening and anti-aliasing, so disable it for
// this process unless TOTK_VKBASALT=1 keeps it (adapted from xc2-recomp runtime/vk_device.c vkbasalt_off, MIT).
static void vkbasalt_off(void) {
#ifndef _WIN32
    char v[16];
    if (plat_getenv("DISABLE_VKBASALT", v, sizeof v)) return;
    const char *keep = cfg_get("TOTK_VKBASALT");
    if (keep && *keep && strcmp(keep, "0")) {
        rt_log("vk: vkBasalt layer kept (TOTK_VKBASALT=%s)", keep);
        return;
    }
    plat_setenv("DISABLE_VKBASALT", "1");
    if (plat_getenv("ENABLE_VKBASALT", v, sizeof v))
        rt_log("vk: vkBasalt layer off for the game (ENABLE_VKBASALT is set; TOTK_VKBASALT=1 keeps it)");
#endif
}

#if defined(_WIN32)
// Qualcomm's Windows driver picks tiled or direct rendering per pass by itself, and a pass that goes on through a barrier
// then shows stale 16x4 pixel blocks (X1-85, driver 31.0.178.0, whatever the barrier says); with direct rendering it does
// not. No Vulkan call asks for that, but the driver reads a settings file from the folder QGL_SETTINGS_PATH names when it
// loads. TOTK_ADRENO_DIRECT (adreno_direct): the game writes one to a folder of its own under the temporary directory, for
// this process alone, and deletes it once the device exists. The two extension lines make the driver list what it
// otherwise hides: the feedback loop layout (133.1 and newer), and one the game does not use, which shows that the driver
// took the file (create_device).
// By default on the X1-85 (0C36) and the X1-45 (0D17), which share one Vulkan driver file (qcdx8380). The driver of the X2
// GPUs (0F36 and 0FF5, qcdx8480 32.0.187.1) reads the file the same way, but the game never ran there, so only
// adreno_direct = 1 turns it on. Windows' hardware IDs tell the GPUs apart before any Vulkan driver is loaded.
static int qgl_asked;   // the settings file was written for this device
static char qgl_dir[700], qgl_file[740];
static void adreno_settings_begin(void) {
    char tmp[600], own[PLAT_PATH_MAX * 2];   // a buffer the value does not fit in reads as unset
    const char *v = cfg_get("TOTK_ADRENO_DIRECT");
    int on = plat_display_adapter("VEN_QCOM&DEV_0C36") || plat_display_adapter("VEN_QCOM&DEV_0D17");
    if (v && !strcmp(v, "1")) on |= plat_display_adapter("VEN_QCOM&DEV_0F36") || plat_display_adapter("VEN_QCOM&DEV_0FF5");
    qgl_asked = 0;
    if (!on || (v && !strcmp(v, "0")) || plat_getenv("QGL_SETTINGS_PATH", own, sizeof own) || !plat_temp_dir(tmp, sizeof tmp))
        return;
    snprintf(qgl_dir, sizeof qgl_dir, "%s/totk-adreno-%u", tmp, (unsigned)plat_process_id());
    snprintf(qgl_file, sizeof qgl_file, "%s/qgl_config.txt", qgl_dir);
    static const char text[] = "0x0=0x8675309\nRenderMode=Direct\nVK_EXT_attachment_feedback_loop_layout=1\n"
                               "VK_EXT_rasterization_order_attachment_access=1\n";
    plat_file_mkdir_p(qgl_dir);
    qgl_asked = plat_file_write(qgl_file, text, sizeof text - 1) && plat_setenv("QGL_SETTINGS_PATH", qgl_dir);
    if (!qgl_asked) rt_log("vk: adreno_direct: no settings file in %s", qgl_dir);
}
static void adreno_settings_end(void) {
    if (!qgl_file[0]) return;
    plat_setenv("QGL_SETTINGS_PATH", NULL);
    plat_file_delete(qgl_file);
    plat_fs_rmdir(qgl_dir);
    qgl_file[0] = 0;
}
#else
enum { qgl_asked = 0 };
static void adreno_settings_begin(void) {}
static void adreno_settings_end(void) {}
#endif

static int create_instance(void) {
    adreno_settings_begin();   // before anything loads the driver
    mesa_cache_beside_exe();
    vkbasalt_off();
    const char *ext[12];
    uint32_t n_ext = (uint32_t)gfx_window_vk_extensions(ext, 7);
    const char *layers[] = {"VK_LAYER_KHRONOS_validation"};
    int validate = cfg_bool("TOTK_VK_VALIDATION");
    if (!validate) validation_gap = "validation off (TOTK_VK_VALIDATION=1 to enable)";
    if (validate && !layer_present(layers[0])) {
        validation_gap = "validation layer unavailable";
        rt_log("vk: TOTK_VK_VALIDATION set but %s is unavailable; continuing without", layers[0]);
        validate = 0;
    }
    ab_want = cfg_bool("TOTK_ADDR_REPORT") && instance_ext_present(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    if (ab_want && !ab_ring && !(ab_ring = calloc(AB_N, sizeof *ab_ring))) ab_want = 0;
    if (validate || ab_want) ext[n_ext++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    if (vk_hdr_wanted() && instance_ext_present(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME))   // HDR10 surface formats
        ext[n_ext++] = VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME;
    vk_dlaa_instance_exts(ext, &n_ext, 12);
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "TotK Recomp",
                             .pEngineName = "TotK Recomp", .apiVersion = VK_API_VERSION_1_3};
    VkInstanceCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app,
                               .enabledExtensionCount = n_ext, .ppEnabledExtensionNames = ext,
                               .enabledLayerCount = validate ? 1 : 0, .ppEnabledLayerNames = layers};
    rdoc_init();
    VkResult r = vkCreateInstance(&ci, NULL, &g_vk.instance);
    if (r != VK_SUCCESS) { rt_log("vk: vkCreateInstance failed (%d); is a Vulkan 1.3 driver installed?", (int)r); return 0; }
    g_vk.validation = validate;
    if (validate || ab_want) {
        PFN_vkCreateDebugUtilsMessengerEXT f =
            (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(g_vk.instance, "vkCreateDebugUtilsMessengerEXT");
        VkDebugUtilsMessengerCreateInfoEXT mi = {
            .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
            .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT |
                               (ab_want ? VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT : 0),
            .messageType = (validate ? VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                                       VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT : 0) |
                           (ab_want ? VK_DEBUG_UTILS_MESSAGE_TYPE_DEVICE_ADDRESS_BINDING_BIT_EXT : 0),
            .pfnUserCallback = debug_cb};
        if (!f || f(g_vk.instance, &mi, NULL, &g_vk.messenger) != VK_SUCCESS) {
            ab_want = 0;
            if (validate) validation_gap = "validation callback unavailable";
        }
    }
    return 1;
}

static const char *const k_required_ext[] = {
    VK_KHR_SWAPCHAIN_EXTENSION_NAME, VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME, VK_EXT_DEPTH_CLIP_CONTROL_EXTENSION_NAME};

// Name of the first missing required extension, or NULL.
static const char *missing_required(VkPhysicalDevice pd) {
    uint32_t n = 0;
    vkEnumerateDeviceExtensionProperties(pd, NULL, &n, NULL);
    VkExtensionProperties *e = calloc(n ? n : 1, sizeof *e);
    vkEnumerateDeviceExtensionProperties(pd, NULL, &n, e);
    const char *miss = NULL;
    for (size_t i = 0; i < sizeof k_required_ext / sizeof *k_required_ext && !miss; i++)
        if (!has_ext(e, n, k_required_ext[i])) miss = k_required_ext[i];
    free(e);
    return miss;
}

// Graphics+compute family that can present to the window.
static uint32_t find_gfx_family(VkPhysicalDevice pd, const VkQueueFamilyProperties *qp, uint32_t nq) {
    for (uint32_t i = 0; i < nq; i++)
        if ((qp[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && (qp[i].queueFlags & VK_QUEUE_COMPUTE_BIT) &&
            gfx_window_vk_presentable(g_vk.instance, pd, i))
            return i;
    return UINT32_MAX;
}

static int name_has(const char *s, const char *sub) {
    for (size_t n = strlen(sub); *s; s++)
        if (!strncasecmp(s, sub, n)) return 1;
    return 0;
}

// The GPUs of Qualcomm's qcdx8380 Windows driver, the X1-85 and the X1-45: Vulkan's device ID is the hardware ID of the
// driver's INF, ACPI\VEN_QCOM&DEV_0C36 and DEV_0D17, as text. 31.0.121.0 is the first of it that runs the game well:
// 117.0 and older lose the depth write state across a pipeline bind, and 105.0 can hang the display. Vulkan reports a
// number of its own that goes up with the Windows one (112.0: 0.827.0, 117.0: 0.834.0, 121.0: 0.840.0, 128.0: 0.843.0,
// 133.1: 0.851.0, 178.0: 0.893.0). Before a device is made on an older one, the player gets a warning
// (TOTK_ADRENO_DRIVER_WARNING=0 leaves only the log line).
// 0.840.0 is the first Vulkan driverVersion that runs the game well. Compare only the major and minor fields: the
// variant bits of driverVersion are driver-specific, so a raw comparison against one encoding warns on every driver
// whose variant differs.
static int adreno_driver_too_old(uint32_t driver_version) {
    uint32_t major = VK_API_VERSION_MAJOR(driver_version), minor = VK_API_VERSION_MINOR(driver_version);
    return major == 0 && minor < 840;
}

static void warn_adreno_driver(void) {
    const VkPhysicalDeviceProperties *p = &g_vk.props;
    if (p->vendorID != 0x5143 || (p->deviceID != 0x36334330u && p->deviceID != 0x37314430u) ||
        !adreno_driver_too_old(p->driverVersion))
        return;
    VkPhysicalDeviceDriverProperties d = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
    VkPhysicalDeviceProperties2 p2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &d};
    vkGetPhysicalDeviceProperties2(g_vk.phys, &p2);
    if (d.driverID != VK_DRIVER_ID_QUALCOMM_PROPRIETARY) return;   // Mesa's Turnip numbers its versions differently
    rt_log("vk: warning: the driver of this %s (Vulkan driver 0.%u.%u) is older than 31.0.121.0 (0.840.0): wrong pictures "
           "and display hangs are possible", p->deviceName, p->driverVersion >> 12 & 0x3ff, p->driverVersion & 0xfff);
    if (cfg_bool("TOTK_ADRENO_DRIVER_WARNING")) lw_warn(menu_text(UI_LW_OLD_ADRENO_DRIVER));
}

// First discrete GPU with Vulkan 1.3, the required extensions and a graphics+present queue; TOTK_GPU_INDEX (index) or
// TOTK_GPU_NAME (case-insensitive part of the name) overrides.
static int pick_device(void) {
    uint32_t n = 0;
    vkEnumeratePhysicalDevices(g_vk.instance, &n, NULL);
    if (!n) { rt_log("vk: no Vulkan device"); return 0; }
    VkPhysicalDevice *pd = calloc(n, sizeof *pd);
    vkEnumeratePhysicalDevices(g_vk.instance, &n, pd);
    const char *e = cfg_get("TOTK_GPU_INDEX");   // no fixed default: the best device when unset
    int want = e && *e ? atoi(e) : -1;
    const char *name = cfg_get("TOTK_GPU_NAME");
    int best = -1, best_score = -1;
    for (uint32_t i = 0; i < n; i++) {
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(pd[i], &p);
        rt_log("vk: gpu %u: %s (type %d, api %u.%u.%u)", i, p.deviceName, (int)p.deviceType, VK_API_VERSION_MAJOR(p.apiVersion),
               VK_API_VERSION_MINOR(p.apiVersion), VK_API_VERSION_PATCH(p.apiVersion));
        if (want >= 0 && (int)i != want) continue;
        if (name && *name && !name_has(p.deviceName, name)) continue;
        if (p.apiVersion < VK_API_VERSION_1_3) { rt_log("vk: gpu %u skipped: Vulkan below 1.3", i); continue; }
        const char *miss = missing_required(pd[i]);
        if (miss) { rt_log("vk: gpu %u skipped: missing extension %s", i, miss); continue; }
        uint32_t nq = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(pd[i], &nq, NULL);
        VkQueueFamilyProperties *qp = calloc(nq ? nq : 1, sizeof *qp);
        vkGetPhysicalDeviceQueueFamilyProperties(pd[i], &nq, qp);
        uint32_t fam = find_gfx_family(pd[i], qp, nq);
        free(qp);
        if (fam == UINT32_MAX) { rt_log("vk: gpu %u skipped: no graphics+compute+present queue family", i); continue; }
        int score = (int)i == want ? 100 : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 3
                  : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2 : 1;
        if (score > best_score) { best_score = score; best = (int)i; }
    }
    if (best < 0) {
        if (want >= 0) rt_log("vk: TOTK_GPU_INDEX=%d is not usable (see above)", want);
        else if (name && *name) rt_log("vk: no usable gpu matches TOTK_GPU_NAME=%s (see above)", name);
        else rt_log("vk: no device with Vulkan 1.3 and the required extensions (see above)");
        free(pd);
        return 0;
    }
    g_vk.phys = pd[best];
    g_vk.device_index = best;
    free(pd);
    vkGetPhysicalDeviceProperties(g_vk.phys, &g_vk.props);
    warn_adreno_driver();   // before anything runs on it
    vkGetPhysicalDeviceMemoryProperties(g_vk.phys, &g_vk.mem_props);
    uint32_t nq = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(g_vk.phys, &nq, NULL);
    VkQueueFamilyProperties *qp = calloc(nq ? nq : 1, sizeof *qp);
    vkGetPhysicalDeviceQueueFamilyProperties(g_vk.phys, &nq, qp);
    g_vk.gfx_family = find_gfx_family(g_vk.phys, qp, nq);
    g_vk.has_sparse_queue = (qp[g_vk.gfx_family].queueFlags & VK_QUEUE_SPARSE_BINDING_BIT) != 0;
    g_vk.xfer_family = g_vk.gfx_family;
    for (uint32_t i = 0; i < nq; i++)   // a family that does transfer only (async DMA engine)
        if ((qp[i].queueFlags & VK_QUEUE_TRANSFER_BIT) && !(qp[i].queueFlags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT))) {
            g_vk.xfer_family = i;
            break;
        }
    free(qp);
    rt_log("vk: using gpu %d: %s", best, g_vk.props.deviceName);
    return 1;
}

typedef struct {
    VkPhysicalDeviceFeatures2 f2;
    VkPhysicalDeviceVulkan11Features f11;
    VkPhysicalDeviceVulkan12Features f12;
    VkPhysicalDeviceVulkan13Features f13;
    VkPhysicalDeviceDepthClipControlFeaturesEXT clip;
    VkPhysicalDeviceCustomBorderColorFeaturesEXT cbc;
    VkPhysicalDeviceExtendedDynamicStateFeaturesEXT eds;
    VkPhysicalDeviceExtendedDynamicState2FeaturesEXT eds2;
    VkPhysicalDeviceExtendedDynamicState3FeaturesEXT eds3;
    VkPhysicalDeviceVertexInputDynamicStateFeaturesEXT vids;
    VkPhysicalDeviceConditionalRenderingFeaturesEXT cond;
    VkPhysicalDeviceTransformFeedbackFeaturesEXT xfb;
    VkPhysicalDeviceProvokingVertexFeaturesEXT pv;
    VkPhysicalDeviceRobustness2FeaturesEXT rob2;
    VkPhysicalDeviceFaultFeaturesEXT fault;
    VkPhysicalDeviceFragmentShaderInterlockFeaturesEXT fsi;
    VkPhysicalDeviceGraphicsPipelineLibraryFeaturesEXT gpl;
    VkPhysicalDeviceAttachmentFeedbackLoopLayoutFeaturesEXT fbl;
    VkPhysicalDeviceDynamicRenderingLocalReadFeaturesKHR lr;
    VkPhysicalDeviceAddressBindingReportFeaturesEXT abr;
    VkPhysicalDevicePresentIdFeaturesKHR pid;
    VkPhysicalDeviceCooperativeMatrixFeaturesKHR coop;   // FSR 4 (vk_ffx.c)
#ifdef VK_EXT_SHADER_FLOAT8_EXTENSION_NAME
    VkPhysicalDeviceShaderFloat8FeaturesEXT f8;          // FSR 4 (vk_ffx.c)
#endif
    VkPhysicalDeviceAntiLagFeaturesAMD al;
} FeatureChain;

static int create_device(void) {
    uint32_t ne = 0;
    vkEnumerateDeviceExtensionProperties(g_vk.phys, NULL, &ne, NULL);
    VkExtensionProperties *ep = calloc(ne ? ne : 1, sizeof *ep);
    vkEnumerateDeviceExtensionProperties(g_vk.phys, NULL, &ne, ep);
    const char *ext[52];
    uint32_t n_ext = 0;
    for (size_t i = 0; i < sizeof k_required_ext / sizeof *k_required_ext; i++) ext[n_ext++] = k_required_ext[i];
    vk_caps_driver(g_vk.phys);
    // VK_EXT_external_memory_host is optional: without it (or with TOTK_VK_NO_HOST_IMPORT=1, which tests that path on
    // any GPU) CPU-visible pools get shadow storage (vk_memory.c mirror_mode).
    // Adreno X1-85 (Windows 31.0.178.0) advertises host imports, but VirtualFree(MEM_DECOMMIT) fails with error 87
    // on the imported pages even after vkFreeMemory. The guest can unmap them as soon as vk_memory.c pool_fini returns,
    // before the next submission retires the import (retire_value), and a save load does: memory.c decommit stops the
    // game (#1124). Qualcomm's Windows driver therefore gets shadow storage unless TOTK_VK_NO_HOST_IMPORT=0 asks for
    // imports, to test whether another driver still has the bug (--probe-vkmem test_pool_unmap).
    const char *no_import = cfg_get("TOTK_VK_NO_HOST_IMPORT");
    g_vk.has_external_memory_host = has_ext(ep, ne, VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME) &&
                                   !(no_import && *no_import && strcmp(no_import, "0"));
    if (g_vk.has_external_memory_host && vk_caps.qualcomm_win && !(no_import && *no_import)) {
        rt_log("vk: host import off on Qualcomm's Windows driver: imported pages refuse decommit (TOTK_VK_NO_HOST_IMPORT=0 keeps it)");
        g_vk.has_external_memory_host = 0;
    }
    if (g_vk.has_external_memory_host) ext[n_ext++] = VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME;
    vk_mem_class_log(&g_vk.props, &g_vk.mem_props, g_vk.has_external_memory_host);

    FeatureChain *c = calloc(1, sizeof *c);
    void **tail = &c->f2.pNext;
#define CHAIN(member, stype) do { c->member.sType = stype; *tail = &c->member; tail = &c->member.pNext; } while (0)
    c->f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    CHAIN(f11, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES);
    CHAIN(f12, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES);
    CHAIN(f13, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES);
    CHAIN(clip, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_CLIP_CONTROL_FEATURES_EXT);
#define OPTIONAL_EXT(flag, name, member, stype) do { \
        if (has_ext(ep, ne, name)) { g_vk.flag = 1; ext[n_ext++] = name; CHAIN(member, stype); } } while (0)
    OPTIONAL_EXT(has_custom_border_color, VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME, cbc, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT);
    OPTIONAL_EXT(has_eds, VK_EXT_EXTENDED_DYNAMIC_STATE_EXTENSION_NAME, eds, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_FEATURES_EXT);
    OPTIONAL_EXT(has_eds2, VK_EXT_EXTENDED_DYNAMIC_STATE_2_EXTENSION_NAME, eds2, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_2_FEATURES_EXT);
    OPTIONAL_EXT(has_eds3, VK_EXT_EXTENDED_DYNAMIC_STATE_3_EXTENSION_NAME, eds3, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT);
    OPTIONAL_EXT(has_vertex_input_dynamic_state, VK_EXT_VERTEX_INPUT_DYNAMIC_STATE_EXTENSION_NAME, vids, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_INPUT_DYNAMIC_STATE_FEATURES_EXT);
    OPTIONAL_EXT(has_conditional_rendering, VK_EXT_CONDITIONAL_RENDERING_EXTENSION_NAME, cond, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CONDITIONAL_RENDERING_FEATURES_EXT);
    OPTIONAL_EXT(has_transform_feedback, VK_EXT_TRANSFORM_FEEDBACK_EXTENSION_NAME, xfb, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_FEATURES_EXT);
    OPTIONAL_EXT(has_provoking_vertex, VK_EXT_PROVOKING_VERTEX_EXTENSION_NAME, pv, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROVOKING_VERTEX_FEATURES_EXT);
    OPTIONAL_EXT(has_robustness2, VK_EXT_ROBUSTNESS_2_EXTENSION_NAME, rob2, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT);
    OPTIONAL_EXT(has_device_fault, VK_EXT_DEVICE_FAULT_EXTENSION_NAME, fault, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_EXT);
    // Ryujinx's SPIR-V declares fragment shader interlock whenever the host reports it (vk_pipeline.c spirv_fixup).
    OPTIONAL_EXT(has_fragment_shader_interlock, VK_EXT_FRAGMENT_SHADER_INTERLOCK_EXTENSION_NAME, fsi,
                 VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADER_INTERLOCK_FEATURES_EXT);
    // The GPU address map for device faults (ab_record), with the messenger made for it
    int has_abr = 0;
    if (ab_want && has_ext(ep, ne, VK_EXT_DEVICE_ADDRESS_BINDING_REPORT_EXTENSION_NAME)) {
        has_abr = 1;
        ext[n_ext++] = VK_EXT_DEVICE_ADDRESS_BINDING_REPORT_EXTENSION_NAME;
        CHAIN(abr, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ADDRESS_BINDING_REPORT_FEATURES_EXT);
    }
    // Feedback loops (vk.h VkCtx.feedback): the layout, and barriers inside dynamic rendering
    int has_fbl = 0, has_lr = 0;
    if (has_ext(ep, ne, VK_EXT_ATTACHMENT_FEEDBACK_LOOP_LAYOUT_EXTENSION_NAME) &&
        has_ext(ep, ne, VK_KHR_DYNAMIC_RENDERING_LOCAL_READ_EXTENSION_NAME)) {
        has_fbl = has_lr = 1;
        ext[n_ext++] = VK_EXT_ATTACHMENT_FEEDBACK_LOOP_LAYOUT_EXTENSION_NAME;
        ext[n_ext++] = VK_KHR_DYNAMIC_RENDERING_LOCAL_READ_EXTENSION_NAME;
        CHAIN(fbl, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ATTACHMENT_FEEDBACK_LOOP_LAYOUT_FEATURES_EXT);
        CHAIN(lr, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_LOCAL_READ_FEATURES_KHR);
    } else if (vk_caps.qualcomm_win && qgl_asked && has_ext(ep, ne, VK_KHR_DYNAMIC_RENDERING_LOCAL_READ_EXTENSION_NAME)) {
        has_lr = 1;
        ext[n_ext++] = VK_KHR_DYNAMIC_RENDERING_LOCAL_READ_EXTENSION_NAME;
        CHAIN(lr, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_LOCAL_READ_FEATURES_KHR);
    }
    vk_dlaa_device_exts(ep, ne, ext, &n_ext, 40);   // NGX's or FSR 4's; the twelve slots after it stay for the nine below
    // FSR 4's shader extensions (vk_ffx_device_exts) are enabled with their features, as far as the driver reports them
    for (uint32_t i = 0; i < n_ext; i++) {
        if (!strcmp(ext[i], VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME))
            CHAIN(coop, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR);
#ifdef VK_EXT_SHADER_FLOAT8_EXTENSION_NAME
        else if (!strcmp(ext[i], VK_EXT_SHADER_FLOAT8_EXTENSION_NAME))
            CHAIN(f8, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT8_FEATURES_EXT);
#endif
    }
    if (has_ext(ep, ne, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME)) { g_vk.has_memory_budget = 1; ext[n_ext++] = VK_EXT_MEMORY_BUDGET_EXTENSION_NAME; }
    // GPU timestamps on the CPU clock (vk_sync.c): the perf line splits GPU idle time into waiting for a submission or not.
    if (has_ext(ep, ne, VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME)) { g_vk.has_calibrated = 2; ext[n_ext++] = VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME; }
    else if (has_ext(ep, ne, VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME)) { g_vk.has_calibrated = 1; ext[n_ext++] = VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME; }
    if (vk_hdr_wanted() && has_ext(ep, ne, VK_EXT_HDR_METADATA_EXTENSION_NAME)) {   // the display's peak (vk_hdr_metadata)
        g_vk.has_hdr_metadata = 1;
        ext[n_ext++] = VK_EXT_HDR_METADATA_EXTENSION_NAME;
    }
    // GPU breadcrumbs for a lost device (vk_crumbs.c): AMD's drivers and RADV report it.
    if (has_ext(ep, ne, VK_AMD_BUFFER_MARKER_EXTENSION_NAME)) { g_vk.has_buffer_marker = 1; ext[n_ext++] = VK_AMD_BUFFER_MARKER_EXTENSION_NAME; }
    // Pass marks on NVIDIA (vk_crumbs.c): checkpoints only with TOTK_PASS_CRUMBS=1, since NVIDIA documents a cost for
    // the extension. NVIDIA's drivers report it, AMD's do not.
    if (vk_pass_marks_want_nv() && has_ext(ep, ne, VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS_EXTENSION_NAME)) {
        g_vk.has_nv_checkpoints = 1;
        ext[n_ext++] = VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS_EXTENSION_NAME;
    }
    // Low latency (the reflex setting). on and boost: NVIDIA Reflex (VK_NV_low_latency2, which requires
    // VK_KHR_present_id), as before Anti-Lag came in, so a GPU without Reflex still gets nothing new from them. auto:
    // Reflex, or AMD Anti-Lag 2 (VK_AMD_anti_lag: RADV and AMD's Windows driver) on a GPU without Reflex. Only one of
    // the two runs. off (the default) enables neither extension.
    const char *rv = cfg_value("TOTK_REFLEX");
    if (strcmp(rv, "off") != 0 && strcmp(rv, "0") != 0) {
        int want_antilag = !strcmp(rv, "auto");
        if (has_ext(ep, ne, VK_KHR_PRESENT_ID_EXTENSION_NAME) && has_ext(ep, ne, "VK_NV_low_latency2")) {
            g_vk.has_nv_reflex = 1;
            ext[n_ext++] = VK_KHR_PRESENT_ID_EXTENSION_NAME;
            ext[n_ext++] = "VK_NV_low_latency2";
            CHAIN(pid, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR);
        } else if (want_antilag && has_ext(ep, ne, VK_AMD_ANTI_LAG_EXTENSION_NAME)) {
            g_vk.has_amd_antilag = 1;
            ext[n_ext++] = VK_AMD_ANTI_LAG_EXTENSION_NAME;
            CHAIN(al, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ANTI_LAG_FEATURES_AMD);
        } else if (want_antilag) {
            rt_log("Low latency: neither VK_NV_low_latency2 nor VK_AMD_anti_lag is available");
        } else {
            rt_log("Reflex: VK_NV_low_latency2 not available");
        }
    }
    // Graphics pipeline library: chained last so it can be dropped again when vk_caps_gpl declines it.
    void **gpl_link = NULL;
    if (has_ext(ep, ne, VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME) && has_ext(ep, ne, VK_EXT_GRAPHICS_PIPELINE_LIBRARY_EXTENSION_NAME)) {
        ext[n_ext++] = VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME;
        ext[n_ext++] = VK_EXT_GRAPHICS_PIPELINE_LIBRARY_EXTENSION_NAME;
        gpl_link = tail;
        CHAIN(gpl, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GRAPHICS_PIPELINE_LIBRARY_FEATURES_EXT);
    }
    free(ep);

    // The driver fills the chain with what it supports; the same chain then enables all of it (robustBufferAccess
    // stays on: guest shaders index constant buffers freely and out-of-range reads must stay harmless).
    vkGetPhysicalDeviceFeatures2(g_vk.phys, &c->f2);
    vk_caps_features(&c->f2.features);
    if (gpl_link) {
        VkPhysicalDeviceGraphicsPipelineLibraryPropertiesEXT gp = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GRAPHICS_PIPELINE_LIBRARY_PROPERTIES_EXT};
        VkPhysicalDeviceProperties2 p2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &gp};
        vkGetPhysicalDeviceProperties2(g_vk.phys, &p2);
        if (!vk_caps_gpl(&c->gpl, &gp)) { *gpl_link = NULL; n_ext -= 2; }
    }
    const VkPhysicalDeviceFeatures *h = &c->f2.features;
    const char *miss = vk_missing_present_feature(&c->f13);
    if (!c->f12.timelineSemaphore) miss = "timelineSemaphore";
    else if (!h->shaderStorageImageWriteWithoutFormat) miss = "shaderStorageImageWriteWithoutFormat";
    else if (!c->clip.depthClipControl) miss = "depthClipControl";
    else if (!h->samplerAnisotropy) miss = "samplerAnisotropy";
    else if (!h->independentBlend) miss = "independentBlend";
    else if (!h->geometryShader) miss = "geometryShader";
    else if (!h->textureCompressionBC) miss = "textureCompressionBC";
    if (miss) { rt_log("vk: required feature missing on %s: %s", g_vk.props.deviceName, miss); free(c); return 0; }
    if (!c->fault.deviceFault) g_vk.has_device_fault = 0;   // vkGetDeviceFaultInfoEXT needs the feature, not just the extension
    // Vulkan 1.3 requires the feature, and the chain goes to vkCreateDevice as the driver filled it, so it is enabled
    // wherever reported; vk_pipeline.c spirv_demote emits OpDemoteToHelperInvocation only when it is.
    vk_caps.demote = c->f13.shaderDemoteToHelperInvocation;
    vk_caps.sparse_buf = g_vk.has_sparse_queue && c->f2.features.sparseBinding && c->f2.features.sparseResidencyBuffer;
    rt_log("vk: sparse buffer mirrors: %s (queue %d, binding %d, residency %d)",
           vk_caps.sparse_buf ? "available" : "unavailable", g_vk.has_sparse_queue,
           (int)c->f2.features.sparseBinding, (int)c->f2.features.sparseResidencyBuffer);
    vk_mem_sparse_configure();
    rt_log("vk: GPU address map for device faults: %s",
           has_abr && c->abr.reportAddressBinding ? "on (VK_EXT_device_address_binding_report, TOTK_ADDR_REPORT=1)"
           : !ab_want ? "off (TOTK_ADDR_REPORT=1 turns it on; it slows recording on some drivers)"
                      : "unavailable (no VK_EXT_device_address_binding_report)");
    g_vk.has_buffer_device_address = c->f12.bufferDeviceAddress;
    // VkPresentIdKHR on a present needs the presentId feature, not just the extension
    if (g_vk.has_nv_reflex && !c->pid.presentId) {
        g_vk.has_nv_reflex = 0;
        rt_log("Reflex: VK_NV_low_latency2 not available (no presentId feature)");
    }
    if (g_vk.has_amd_antilag && !c->al.antiLag) {
        g_vk.has_amd_antilag = 0;
        rt_log("Anti-Lag: VK_AMD_anti_lag not available (no antiLag feature)");
    }
    if (g_vk.has_amd_antilag) rt_log("Anti-Lag: AMD Anti-Lag 2 on (VK_AMD_anti_lag)");
    g_vk.has_astc_ldr = h->textureCompressionASTC_LDR;
    {
        // Intel GPUs (both integrated and discrete Arc) render glitches with attachment feedback loop layouts—such as
        // flickering text, sky slivers, and orange triangle seams—so default them to pass restarts instead unless
        // TOTK_FEEDBACK explicitly overrides it (SavageWindRecomp, runtime/nvn/vulkan/device.c, create_device).
        const char *e = cfg_get("TOTK_FEEDBACK");
        int explicit = e && *e;
        int want_off = explicit && !strcmp(e, "0");
        int want_restart = explicit && !strcmp(e, "restart");
        int intel_gpu = g_vk.props.vendorID == 0x8086;
        int layout_ok = has_fbl && has_lr && c->fbl.attachmentFeedbackLoopLayout && c->lr.dynamicRenderingLocalRead;
        g_vk.feedback = want_off ? VK_FEEDBACK_OFF
                      : want_restart || (intel_gpu && !explicit) || !layout_ok ? VK_FEEDBACK_RESTART
                      : VK_FEEDBACK_LAYOUT;
        g_vk.fb_layout = VK_IMAGE_LAYOUT_ATTACHMENT_FEEDBACK_LOOP_OPTIMAL_EXT;
        // adreno_direct: only when the driver shows that it read the settings file (adreno_settings_begin)
        int direct = vk_caps.qualcomm_win && qgl_asked &&
                     has_ext(ep, ne, VK_EXT_RASTERIZATION_ORDER_ATTACHMENT_ACCESS_EXTENSION_NAME);
        if (vk_caps.qualcomm_win) rt_log("vk: direct rendering on Adreno (TOTK_ADRENO_DIRECT) %s", direct ? "on" : "off");
        if (!want_off && !want_restart && direct && !layout_ok && has_lr && c->lr.dynamicRenderingLocalRead)
            g_vk.feedback = VK_FEEDBACK_LAYOUT, g_vk.fb_general = 1, g_vk.fb_layout = VK_IMAGE_LAYOUT_GENERAL;
        const char *mode = g_vk.fb_general ? "GENERAL layout + by-region barrier"
                         : g_vk.feedback == VK_FEEDBACK_OFF ? "off (TOTK_FEEDBACK=0)"
                         : g_vk.feedback == VK_FEEDBACK_LAYOUT ? "feedback layout + by-region barrier"
                         : want_restart ? "pass restart + full barrier (TOTK_FEEDBACK=restart)"
                         : !layout_ok ? "pass restart + full barrier (missing extension/feature)"
                         : "pass restart + full barrier (default on Intel GPUs)";
        // fb_model projects the bound vertex range and counts out-of-range fetches as the origin, which only
        // robustBufferAccess2 guarantees, and it reads only mirrored imports (vk_memory.c vk_mem_geometry_source).
        const char *fb_mode = cfg_get("TOTK_FEEDBACK_BOUNDS");
        int bounds = fb_mode && !strcmp(fb_mode, "check") ? VK_BOUNDS_CHECK :
                     fb_mode && !strcmp(fb_mode, "force") ? VK_BOUNDS_FORCE : rt_knob("FEEDBACK_BOUNDS", "1");
        g_vk.feedback_bounds = g_vk.feedback == VK_FEEDBACK_LAYOUT && g_vk.has_robustness2 && c->rob2.robustBufferAccess2 &&
                               vk_mirror_on && g_vk.has_external_memory_host && !vk_mem_shadow_on() &&
                               !vk_caps.qualcomm_win ? bounds : 0;
        if (bounds) rt_log("vk: bounded feedback barriers (TOTK_FEEDBACK_BOUNDS) %s",
                           !g_vk.feedback_bounds ? "unavailable" : bounds == VK_BOUNDS_CHECK ? "check" :
                           bounds == VK_BOUNDS_FORCE ? "forced" : bounds == 2 ? "adaptive in B blocks" : "adaptive");
        rt_log("vk: feedback loops: %s (attachmentFeedbackLoopLayout %d, dynamicRenderingLocalRead %d)",
               mode, has_fbl && c->fbl.attachmentFeedbackLoopLayout, has_lr && c->lr.dynamicRenderingLocalRead);
    }

    float prio = 1.0f;
    VkDeviceQueueCreateInfo qi[2] = {
        {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = g_vk.gfx_family, .queueCount = 1,
         .pQueuePriorities = &prio}};
    uint32_t nqi = 1;
    if (g_vk.xfer_family != g_vk.gfx_family) {
        qi[1] = (VkDeviceQueueCreateInfo){.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
                                          .queueFamilyIndex = g_vk.xfer_family, .queueCount = 1, .pQueuePriorities = &prio};
        nqi = 2;
    }
    // XeSS's required features (vk_xess.c): the SDK patches the chain it is given and may hand back another head.
    // A no-op unless scene_upscaler picked XeSS; never disable a feature the app asked for.
    void *features = &c->f2;
    vk_xess_device_features(&features);
    VkDeviceCreateInfo di = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = features, .queueCreateInfoCount = nqi,
                             .pQueueCreateInfos = qi, .enabledExtensionCount = n_ext, .ppEnabledExtensionNames = ext};
    VkResult r = vkCreateDevice(g_vk.phys, &di, NULL, &g_vk.device);
    adreno_settings_end();
    free(c);
    if (r != VK_SUCCESS) { rt_log("vk: vkCreateDevice failed (%d)", (int)r); return 0; }
    vkGetDeviceQueue(g_vk.device, g_vk.gfx_family, 0, &g_vk.gfx_queue);
    if (g_vk.xfer_family != g_vk.gfx_family) vkGetDeviceQueue(g_vk.device, g_vk.xfer_family, 0, &g_vk.xfer_queue);
    else { g_vk.xfer_queue = g_vk.gfx_queue; g_vk.xfer_shared = 1; }

    VkPhysicalDeviceExternalMemoryHostPropertiesEXT emh = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_MEMORY_HOST_PROPERTIES_EXT};
    VkPhysicalDeviceProperties2 p2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
                                     .pNext = g_vk.has_external_memory_host ? &emh : NULL};
    vkGetPhysicalDeviceProperties2(g_vk.phys, &p2);
    g_vk.min_imported_host_alignment = (uint32_t)emh.minImportedHostPointerAlignment;
    vk_caps_init(&g_vk);

    // Blocks of 64 MiB instead of VMA's 256 (TOTK_VMA_BLOCK_MIB, 0 = VMA's). Since the textures moved to their own pool
    // (vk_memory.c vk_texture_image), the default device-local blocks hold mirrors and other buffers: on the RX 9070
    // after 10 minutes in the field one 256 MiB block held 53 MiB of them, and the headroom thread kept half a block of
    // each device-local type ahead (128 MiB each). Larger buffers than half a block get memory of their own.
    g_vk.vma_block = (VkDeviceSize)cfg_int("TOTK_VMA_BLOCK_MIB") << 20;
    // Integrated GPUs share system memory: 64 MiB blocks (and the spare headroom block per type) avoid reserving over
    // a gigabyte of unused memory compared to VMA's 256 MiB default (adapted from xc2-recomp runtime/vk_device.c, MIT).
    if (!g_vk.vma_block && g_vk.props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) g_vk.vma_block = 64ull << 20;
    if (!g_vk.vma_block) g_vk.vma_block = 256ull << 20;   // VMA_DEFAULT_LARGE_HEAP_BLOCK_SIZE
    VmaAllocatorCreateInfo ai = {.physicalDevice = g_vk.phys, .device = g_vk.device, .instance = g_vk.instance,
                                 .vulkanApiVersion = VK_API_VERSION_1_3, .preferredLargeHeapBlockSize = g_vk.vma_block,
                                 .flags = (g_vk.has_buffer_device_address ? VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT : 0) |
                                          (g_vk.has_memory_budget ? VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT : 0),
                                 .pDeviceMemoryCallbacks = vk_headroom_callbacks()};
    if ((r = vmaCreateAllocator(&ai, &g_vk.vma)) != VK_SUCCESS) { rt_log("vk: vmaCreateAllocator failed (%d)", (int)r); return 0; }

    VkSemaphoreTypeCreateInfo st = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
                                    .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE, .initialValue = 0};
    VkSemaphoreCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext = &st};
    if ((r = vkCreateSemaphore(g_vk.device, &si, NULL, &g_vk.timeline)) != VK_SUCCESS) {
        rt_log("vk: timeline semaphore creation failed (%d)", (int)r);
        return 0;
    }
    vk_crumbs_init(&g_vk);
    return 1;
}

static long g_errors_total;     // outlives the device so the probe can print it after vk_shutdown

static void destroy_all(void) {
    adreno_settings_end();   // a start that failed before create_device
    gfx_window_release_vk();
    if (g_vk.device) vkDeviceWaitIdle(g_vk.device);
    if (g_vk.device) vk_fg_release();
    if (g_vk.device) fsr3_release();
    if (g_vk.device) vk_ffx_release();
    if (g_vk.device) vk_xess_release();
    if (g_vk.device) vk_astc_release();
    if (g_vk.device) vk_deswz_release();
    if (g_vk.device) vk_crumbs_release();
    if (g_vk.device) vk_exec_null_attach_release();
    if (g_vk.device) vk_fbs_release();
    if (g_vk.timeline) vkDestroySemaphore(g_vk.device, g_vk.timeline, NULL);
    vk_mem_sparse_release();
    vk_headroom_stop();
    if (g_vk.vma) vmaDestroyAllocator(g_vk.vma);
    if (g_vk.device) vkDestroyDevice(g_vk.device, NULL);
    if (g_vk.messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT f =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(g_vk.instance, "vkDestroyDebugUtilsMessengerEXT");
        if (f) f(g_vk.instance, g_vk.messenger, NULL);
    }
    if (g_vk.instance) vkDestroyInstance(g_vk.instance, NULL);
    g_errors_total += g_vk.validation_errors;
    memset(&g_vk, 0, sizeof g_vk);
}

long vk_validation_errors_total(void) { return g_errors_total + (g_ready ? g_vk.validation_errors : 0); }

int vk_init(void) {
    plat_mutex_lock(&g_lock);
    vk_memx_init();
    if (!g_ready) {
        memset(&g_vk, 0, sizeof g_vk);
        if (create_instance() && pick_device() && create_device())
            g_ready = 1, vk_mem_host_probe(), vk_upload_pools_init(), vk_headroom_start(), vk_dlaa_init(), vk_fg_init();
        else destroy_all();
    }
    int ok = g_ready;
    plat_mutex_unlock(&g_lock);
    return ok;
}

void vk_shutdown(void) {
    plat_mutex_lock(&g_lock);
    if (g_ready) { destroy_all(); g_ready = 0; }
    plat_mutex_unlock(&g_lock);
}

VkCtx *vk_ctx(void) { return g_ready ? &g_vk : NULL; }
VkInstance vk_instance(void) { return g_vk.instance; }
VkPhysicalDevice vk_phys(void) { return g_vk.phys; }

static const char *fault_address_type(VkDeviceFaultAddressTypeEXT t) {
    switch (t) {
    case VK_DEVICE_FAULT_ADDRESS_TYPE_NONE_EXT: return "none";
    case VK_DEVICE_FAULT_ADDRESS_TYPE_READ_INVALID_EXT: return "read invalid";
    case VK_DEVICE_FAULT_ADDRESS_TYPE_WRITE_INVALID_EXT: return "write invalid";
    case VK_DEVICE_FAULT_ADDRESS_TYPE_EXECUTE_INVALID_EXT: return "execute invalid";
    case VK_DEVICE_FAULT_ADDRESS_TYPE_INSTRUCTION_POINTER_UNKNOWN_EXT: return "instruction pointer (unknown)";
    case VK_DEVICE_FAULT_ADDRESS_TYPE_INSTRUCTION_POINTER_INVALID_EXT: return "instruction pointer (invalid)";
    case VK_DEVICE_FAULT_ADDRESS_TYPE_INSTRUCTION_POINTER_FAULT_EXT: return "instruction pointer (fault)";
    default: return "unknown type";
    }
}

// The query runs once per process. Threads that hit the loss at the same time wait on the lock until it is logged, so
// none of them reaches its rt_fatal and ends the process before the report is written.
void vk_device_fault_report(VkResult r) {
    static PlatMutex lock = PLAT_MUTEX_INIT;
    static int done;
    if (r != VK_ERROR_DEVICE_LOST) return;
    plat_mutex_lock(&lock);
    if (done) { plat_mutex_unlock(&lock); return; }
    done = 1;
    vk_crumbs_report();
    vk_pass_marks_report();
    vk_sync_stall_log();
    vk_present_fault_log();
    vk_mem_fault_log();
    vk_exec_pool_journal_log();
    VkCtx *c = vk_ctx();
    PFN_vkGetDeviceFaultInfoEXT get =
        c && c->has_device_fault ? (PFN_vkGetDeviceFaultInfoEXT)vkGetDeviceProcAddr(c->device, "vkGetDeviceFaultInfoEXT")
                                 : NULL;
    if (!get) {
        rt_log("vk: device lost; no fault report (VK_EXT_device_fault %s)", c && c->has_device_fault ? "has no entry point"
                                                                                                    : "not enabled");
        plat_mutex_unlock(&lock);
        return;
    }
    VkDeviceFaultCountsEXT n = {.sType = VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT};
    VkResult q = get(c->device, &n, NULL);
    if (q != VK_SUCCESS) {
        rt_log("vk: device lost; vkGetDeviceFaultInfoEXT counts failed (%d)", (int)q);
        plat_mutex_unlock(&lock);
        return;
    }
    VkDeviceFaultAddressInfoEXT *ai = calloc(n.addressInfoCount ? n.addressInfoCount : 1, sizeof *ai);
    VkDeviceFaultVendorInfoEXT *vi = calloc(n.vendorInfoCount ? n.vendorInfoCount : 1, sizeof *vi);
    if (!ai || !vi) {
        rt_log("vk: device lost; cannot allocate fault report (%u address infos, %u vendor infos)",
               n.addressInfoCount, n.vendorInfoCount);
        free(ai);
        free(vi);
        plat_mutex_unlock(&lock);
        return;
    }
    VkDeviceFaultInfoEXT info = {.sType = VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT, .pAddressInfos = ai, .pVendorInfos = vi};
    uint64_t binary = n.vendorBinarySize;
    n.vendorBinarySize = 0;   // the vendor binary is not fetched; its size alone is logged
    q = get(c->device, &n, &info);
    if (q != VK_SUCCESS && q != VK_INCOMPLETE) {
        rt_log("vk: device lost; vkGetDeviceFaultInfoEXT failed (%d)", (int)q);
    } else {
        rt_log("vk: device fault: \"%s\" (%u address infos, %u vendor infos, vendor binary %llu bytes)", info.description,
               n.addressInfoCount, n.vendorInfoCount, (unsigned long long)binary);
        // The faulting access lies in the precision-aligned range around the reported address.
        for (uint32_t i = 0; i < n.addressInfoCount; i++) {
            rt_log("vk: device fault address %u: %s at %#llx, precision %#llx", i, fault_address_type(ai[i].addressType),
                   (unsigned long long)ai[i].reportedAddress, (unsigned long long)ai[i].addressPrecision);
            ab_report(ai[i].reportedAddress, ai[i].addressPrecision);
        }
        for (uint32_t i = 0; i < n.vendorInfoCount; i++)
            rt_log("vk: device fault vendor info %u: \"%s\" code %#llx data %#llx", i, vi[i].description,
                   (unsigned long long)vi[i].vendorFaultCode, (unsigned long long)vi[i].vendorFaultData);
    }
    free(ai);
    free(vi);
    plat_mutex_unlock(&lock);
}

int vk_selftest(void) {
    if (!vk_init()) return 1;
    VkCtx *c = &g_vk;
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 64 << 10,
                             .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT};
    VmaAllocationCreateInfo aci = {.usage = VMA_MEMORY_USAGE_AUTO, .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT};
    VkBuffer buf;
    VmaAllocation alloc;
    VkResult r = vmaCreateBuffer(c->vma, &bi, &aci, &buf, &alloc, NULL);
    if (r != VK_SUCCESS) { rt_log("vk selftest: vmaCreateBuffer failed (%d)", (int)r); return 2; }
    vmaDestroyBuffer(c->vma, buf, alloc);

    VkSemaphoreSignalInfo sig = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO, .semaphore = c->timeline, .value = 1};
    if ((r = vkSignalSemaphore(c->device, &sig)) != VK_SUCCESS) { rt_log("vk selftest: vkSignalSemaphore failed (%d)", (int)r); return 3; }
    uint64_t value = 1;
    VkSemaphoreWaitInfo wi = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .semaphoreCount = 1, .pSemaphores = &c->timeline,
                              .pValues = &value};
    if ((r = vkWaitSemaphores(c->device, &wi, 1000000000ull)) != VK_SUCCESS) { rt_log("vk selftest: vkWaitSemaphores failed (%d)", (int)r); return 4; }
    uint64_t now = 0;
    vkGetSemaphoreCounterValue(c->device, c->timeline, &now);
    if (now != 1) { rt_log("vk selftest: timeline value %llu, expected 1", (unsigned long long)now); return 5; }
    return 0;
}

// --probe-vkdevice (host.h)
int probe_vkdevice(void) {
    int rc = vk_selftest();
    VkCtx *c = vk_ctx();
    if (rc || !c) {
        printf("probe-vkdevice: FAILED (selftest %d)\n", rc ? rc : 1);
        vk_mem_shutdown();
        vk_shutdown();
        return 1;
    }
    uint32_t v = c->props.apiVersion;
    printf("probe-vkdevice: device %d \"%s\" api %u.%u.%u, gfx queue family %u, transfer family %u%s, host import alignment %#x\n",
           c->device_index, c->props.deviceName, VK_API_VERSION_MAJOR(v), VK_API_VERSION_MINOR(v), VK_API_VERSION_PATCH(v),
           c->gfx_family, c->xfer_family, c->xfer_shared ? " (shared queue)" : "", c->min_imported_host_alignment);
    printf("probe-vkdevice: optional: custom_border=%d eds=%d eds2=%d eds3=%d vertex_input=%d cond_render=%d xfb=%d provoking=%d "
           "robustness2=%d fault=%d budget=%d bda=%d interlock=%d buffer_marker=%d nv_checkpoints=%d validation=%d\n",
           c->has_custom_border_color, c->has_eds, c->has_eds2, c->has_eds3, c->has_vertex_input_dynamic_state,
           c->has_conditional_rendering, c->has_transform_feedback, c->has_provoking_vertex, c->has_robustness2,
           c->has_device_fault, c->has_memory_budget, c->has_buffer_device_address, c->has_fragment_shader_interlock,
           c->has_buffer_marker, c->has_nv_checkpoints, c->validation);
    vk_mem_shutdown();   // vk_init created upload pools that must go before the allocator
    vk_shutdown();
    char validation[64];
    vk_validation_summary(validation, g_errors_total);
    printf("probe-vkdevice: %s (%s)\n", g_errors_total ? "FAILED" : "passed", validation);
    return g_errors_total ? 1 : 0;
}
