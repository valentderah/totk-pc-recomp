// NVIDIA DLSS Frame Generation (frame_gen = dlssg) through NVIDIA Streamline 2.x on Vulkan.
//
// How it fits the port (vk_dlssg.h has the interface):
// - The executable links vulkan-1.dll as always. With frame_gen = dlssg, vk_dlssg_preinit (vk_device.c vk_init, before
//   the instance) loads Streamline's sl.interposer.dll from the executable's folder, runs slInit, and points vk_sl (the
//   Vulkan calls Streamline intercepts) at the interposer's exports: its vkCreateInstance and vkCreateDevice add what
//   DLSS-G needs, and its vkQueuePresentKHR shows the generated frames between the game's, paced by Streamline and the
//   driver. Every other call goes to the Vulkan loader directly. Without the setting, or without the DLLs, nothing is
//   loaded and vk_sl stays on the loader's functions. The port presents one picture per game frame as before.
// - Per game frame, at the scene's end (vk_dlaa.c fg_motion, the point FSR 3's prepare runs at, with the same
//   inputs): the common constants (camera matrices from the scene camera block, near/far/FOV, depth convention) and
//   the tags of the D32F scene depth and the RG16F camera motion vectors (scene pixels, last frame's position minus
//   this frame's). Both are reused by the next frame, so they are tagged eOnlyValidNow: Streamline copies them into
//   its own images in the replay's command buffer there.
// - The frame is known by its Reflex ID (gfx_present.c vk_reflex_frame_begin), the same number the PCL markers carry:
//   simulation on the game's thread, render submit on the replay thread, present on the present thread. Streamline's
//   Reflex replaces the port's own VK_NV_low_latency2 use (DLSS-G requires Streamline's).
// - The back buffer (the swapchain image) is the colour DLSS-G interpolates: SDR (8-bit sRGB) or HDR10 (A2B10G10R10
//   with the ST.2084 colour space), both of which DLSS-G takes. The scene is smaller than the back buffer (the game's
//   dynamic resolution moves it), so the dynamic resolution flag is set and each tag carries its extent.
// - The HUD-less picture (vk_dlssg.h, vk_dlssg_hudless_*): the replay copies the picture before the HUD's first draw
//   (vk_dlaa.c vk_dlaa_hud, FSR 3's point), and the present thread makes it into a twin of the back buffer the way it
//   makes the back buffer (the same HDR10 encode or colour adjustment, FSR or blit, and black bars), tagged for the
//   frame. No UI alpha is tagged: DLSS-G finds the HUD from the difference.
//
// Written for this port from NVIDIA's Streamline programming guides (ProgrammingGuide.md, ProgrammingGuideDLSS_G.md,
// ProgrammingGuideReflex.md); the Streamline headers (include/, MIT) are compiled against, Streamline's DLLs are loaded
// at run time from the executable's folder.
#include "vk_dlssg.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

extern "C" {
#include "cfg.h"
#include "gfx.h"
#include "host.h"
#include "platform/platform.h"
#include "vk.h"
}

// The loader's functions until Streamline is up (vk_dlssg_preinit)
extern "C" VkSlCalls vk_sl = {vkCreateInstance,        vkCreateDevice,        vkDeviceWaitIdle,
                              vkCreateSwapchainKHR,    vkDestroySwapchainKHR, vkGetSwapchainImagesKHR,
                              vkAcquireNextImageKHR,   vkQueuePresentKHR,     vkDestroySurfaceKHR,
                              nullptr};

static int g_wanted = -1;   // -1: not read yet; 0 as well once Streamline failed to start (the port's Reflex runs then)

extern "C" int vk_dlssg_wanted(void) {
    if (g_wanted < 0) g_wanted = !strcmp(cfg_value("TOTK_FRAME_GEN"), "dlssg");
    return g_wanted;
}

#ifdef _WIN32
#include <sl.h>
#include <sl_consts.h>
#include <sl_dlss_g.h>
#include <sl_pcl.h>
#include <sl_reflex.h>

// ---------------------------------------------------------------- Streamline's API, resolved from sl.interposer.dll
// The headers declare these extern "C" without dllimport; the definitions here forward to the interposer's exports
// (the inline helpers of sl_dlss_g.h, sl_pcl.h and sl_reflex.h reach the plugins through slGetFeatureFunction).
static struct {
    void *lib;
    decltype(&slInit) init;
    decltype(&slShutdown) shutdown;
    decltype(&slIsFeatureSupported) supported;
    decltype(&slGetFeatureRequirements) requirements;
    decltype(&slGetFeatureFunction) function;
    decltype(&slGetNewFrameToken) token;
    decltype(&slSetConstants) constants;
    decltype(&slSetTagForFrame) tag;
} P;

sl::Result slInit(const sl::Preferences &pref, uint64_t v) { return P.init(pref, v); }
sl::Result slShutdown() { return P.shutdown(); }
sl::Result slIsFeatureSupported(sl::Feature f, const sl::AdapterInfo &a) { return P.supported(f, a); }
sl::Result slGetFeatureRequirements(sl::Feature f, sl::FeatureRequirements &r) { return P.requirements(f, r); }
sl::Result slGetFeatureFunction(sl::Feature f, const char *name, void *&fn) { return P.function(f, name, fn); }
sl::Result slGetNewFrameToken(sl::FrameToken *&t, const uint32_t *i) { return P.token(t, i); }
sl::Result slSetConstants(const sl::Constants &c, const sl::FrameToken &t, const sl::ViewportHandle &v) {
    return P.constants(c, t, v);
}
sl::Result slSetTagForFrame(const sl::FrameToken &t, const sl::ViewportHandle &v, const sl::ResourceTag *r, uint32_t n,
                            sl::CommandBuffer *cb) {
    return P.tag(t, v, r, n, cb);
}

// sl.interposer.dll beside the executable, and the functions above from it. 0: missing (DLSS-G off, logged).
static int interposer_load(void) {
    char path[PLAT_PATH_MAX];
    if (!plat_exe_path(path, sizeof path)) return 0;
    char *slash = strrchr(path, '\\');
    char *fwd = strrchr(path, '/');
    if (fwd > slash) slash = fwd;
    size_t at = slash ? (size_t)(slash - path) + 1 : 0;
    if (at + sizeof "sl.interposer.dll" > sizeof path) return 0;
    memcpy(path + at, "sl.interposer.dll", sizeof "sl.interposer.dll");
    P.lib = plat_lib_open(path);
    if (!P.lib) {
        char why[256];
        plat_lib_error(why, sizeof why);
        rt_log("dlssg: cannot load %s (%s): DLSS frame generation off (Streamline's sl.interposer.dll, sl.common.dll, "
               "sl.dlss_g.dll, sl.reflex.dll, sl.pcl.dll and nvngx_dlssg.dll go next to totk.exe)", path, why);
        return 0;
    }
#define SYM(f, name) P.f = (decltype(P.f))plat_lib_sym(P.lib, name)
    SYM(init, "slInit");
    SYM(shutdown, "slShutdown");
    SYM(supported, "slIsFeatureSupported");
    SYM(requirements, "slGetFeatureRequirements");
    SYM(function, "slGetFeatureFunction");
    SYM(token, "slGetNewFrameToken");
    SYM(constants, "slSetConstants");
    SYM(tag, "slSetTagForFrame");
#undef SYM
    if (!P.init || !P.shutdown || !P.supported || !P.requirements || !P.function || !P.token || !P.constants || !P.tag) {
        rt_log("dlssg: %s lacks part of Streamline 2's API: DLSS frame generation off", path);
        return 0;
    }
    return 1;
}

// Streamline's manual hooking (ProgrammingGuideManualHooking.md, Vulkan): the proxies of the calls it intercepts come
// from the interposer's vkGetInstanceProcAddr / vkGetDeviceProcAddr once the instance or the device they belong to
// exists; every other call stays on the loader.
static PFN_vkGetInstanceProcAddr g_gipa;
static PFN_vkGetDeviceProcAddr g_gdpa;
static int g_hooked;   // vk_sl.CreateInstance is Streamline's

static int interposer_vulkan(void) {
    g_gipa = (PFN_vkGetInstanceProcAddr)plat_lib_sym(P.lib, "vkGetInstanceProcAddr");
    g_gdpa = (PFN_vkGetDeviceProcAddr)plat_lib_sym(P.lib, "vkGetDeviceProcAddr");
    PFN_vkCreateInstance ci = g_gipa ? (PFN_vkCreateInstance)g_gipa(VK_NULL_HANDLE, "vkCreateInstance") : nullptr;
    if (!g_gdpa || !ci) return 0;
    vk_sl.CreateInstance = ci;   // adds the instance extensions DLSS-G needs
    g_hooked = 1;
    return 1;
}

extern "C" void vk_dlssg_instance_ready(VkInstance inst) {
    if (!g_hooked) return;
    // the interposer's vkCreateDevice finds the instance of a physical device in a map its vkEnumeratePhysicalDevices
    // fills (sl.interposer vulkan/wrapper.cpp): the port enumerates through the loader, so once through Streamline here
    auto enumerate = (PFN_vkEnumeratePhysicalDevices)g_gipa(inst, "vkEnumeratePhysicalDevices");
    uint32_t n = 0;
    if (enumerate && enumerate(inst, &n, nullptr) == VK_SUCCESS && n) {
        VkPhysicalDevice pd[16];
        if (n > 16) n = 16;
        enumerate(inst, &n, pd);
    }
#define VKI(f) if (auto p = (decltype(vk_sl.f))g_gipa(inst, "vk" #f)) vk_sl.f = p
    VKI(CreateDevice);   // adds the device extensions, features and queues DLSS-G needs, and tells Streamline the device
    VKI(CreateWin32SurfaceKHR);
    VKI(DestroySurfaceKHR);
#undef VKI
}

static void device_calls(VkDevice dev) {
#define VKD(f) if (auto p = (decltype(vk_sl.f))g_gdpa(dev, "vk" #f)) vk_sl.f = p
    VKD(CreateSwapchainKHR);
    VKD(DestroySwapchainKHR);
    VKD(GetSwapchainImagesKHR);
    VKD(AcquireNextImageKHR);
    VKD(QueuePresentKHR);
    VKD(DeviceWaitIdle);
#undef VKD
}

static struct {
    int up;              // slInit succeeded
    int supported;       // DLSS-G supported on the device
    uint32_t requested_frames;   // generated frames (dlssg_frames - 1)
    uint32_t max_multiplier;     // reported by Streamline, 0 until known
    int fps;                     // target output rate, including generated frames
    uint64_t period_ns;          // rendered-frame period while generation is enabled
    volatile int menu;   // vk_dlssg_menu
    // present thread
    int mode_set;        // the mode last given to slDLSSGSetOptions (-1: never)
    uint32_t frames_set;
    uint32_t sc_w, sc_h;
    VkFormat sc_fmt;
    uint64_t presents, last_state_present;
    unsigned ov_ver = ~0u;       // cfg_version when ov_on was read
    int ov_on;                   // the performance overlay is on (TOTK_PERF_OVERLAY): the state is read every present
    volatile uint64_t extra_shown;   // pictures Streamline presented beyond the game's own (vk_dlssg_extra_presented)
    volatile int generating;         // the last game present came out as more than one picture (vk_dlssg_generating)
    // replay thread
    volatile uint64_t last_tag_frame;   // the last frame tagged (the present thread turns generation off without tags)
    uint64_t tags, tag_fail, cuts;
    double prev_vp[16];  // last frame's view-projection, game convention (M * v), depth 0..1
    int have_prev;
    uint64_t logged_tags;
} S = {.mode_set = -1};

static const sl::ViewportHandle kViewport{0u};

static void sl_log(sl::LogType type, const char *msg) {
    if (type == sl::LogType::eInfo && !cfg_bool("TOTK_DLSSG_VERBOSE")) return;
    static int said;
    if (type != sl::LogType::eInfo && said++ > 200) return;   // a message per frame would fill the log
    size_t n = strlen(msg);
    while (n && (msg[n - 1] == '\n' || msg[n - 1] == '\r')) n--;
    rt_log("dlssg: sl %s: %.*s", type == sl::LogType::eError ? "error" : type == sl::LogType::eWarn ? "warn" : "info",
           (int)n, msg);
}

static const char *res_name(sl::Result r) {
    static char b[32];
    snprintf(b, sizeof b, "%d", (int)r);
    return b;
}

static int preinit(void);

extern "C" int vk_dlssg_preinit(void) {
    if (!vk_dlssg_wanted()) return 0;
    if (preinit()) return 1;
    g_wanted = 0;
    return 0;
}

static int preinit(void) {
    static wchar_t dir[PLAT_PATH_MAX];
    if (!plat_exe_dir_wide(dir, PLAT_PATH_MAX)) {
        rt_log("dlssg: cannot name the executable's folder: DLSS frame generation off");
        return 0;
    }
    if (!interposer_load()) return 0;
    static const wchar_t *paths[1];
    paths[0] = dir;
    static const sl::Feature features[] = {sl::kFeatureDLSS_G, sl::kFeatureReflex, sl::kFeaturePCL};
    sl::Preferences pref{};
    pref.showConsole = false;
    pref.logLevel = cfg_bool("TOTK_DLSSG_VERBOSE") ? sl::LogLevel::eVerbose : sl::LogLevel::eDefault;
    pref.pathsToPlugins = paths;
    pref.numPathsToPlugins = 1;
    pref.pathToLogsAndData = dir;     // sl.log beside the executable
    pref.logMessageCallback = sl_log;
    // no over-the-air plugin downloads: the DLLs beside the executable are the ones that run
    pref.flags = sl::PreferenceFlags::eDisableCLStateTracking | sl::PreferenceFlags::eUseFrameBasedResourceTagging |
                 sl::PreferenceFlags::eUseManualHooking;   // vk_sl: the interposer only for the calls it intercepts
    pref.featuresToLoad = features;
    pref.numFeaturesToLoad = (uint32_t)(sizeof features / sizeof features[0]);
    pref.applicationId = 231313132;   // the id NVIDIA's samples use for builds without an NVIDIA-issued one (vk_dlaa.c)
    pref.engine = sl::EngineType::eCustom;
    pref.engineVersion = "totk-pc-recomp";
    pref.projectId = "6f3b2a4e-7d1c-4b8e-9a35-1c2d3e4f5a6b";
    pref.renderAPI = sl::RenderAPI::eVulkan;
    sl::Result r = slInit(pref, sl::kSDKVersion);
    if (r != sl::Result::eOk) {
        rt_log("dlssg: slInit failed (%s): DLSS frame generation off (sl.interposer.dll and the sl.*.dll plugins must "
               "be next to totk.exe)", res_name(r));
        return 0;
    }
    if (!interposer_vulkan()) {
        rt_log("dlssg: sl.interposer.dll lacks vkGetInstanceProcAddr or vkGetDeviceProcAddr: DLSS frame generation off");
        slShutdown();
        return 0;
    }
    S.up = 1;
    plat_exit_hook(vk_dlssg_exit);   // every plat_exit from here on ends the process without unloading Streamline
    int x = cfg_int("TOTK_DLSSG_FRAMES");
    if (x < 2) x = 2;
    if (x > 6) x = 6;
    S.requested_frames = x - 1;
    S.fps = cfg_int("TOTK_DLSSG_FPS");
    rt_log("dlssg: Streamline up (SDK %llx), DLSS-G %dx requested", (unsigned long long)sl::kSDKVersion, x);
    return 1;
}

extern "C" void vk_dlssg_device_ready(VkPhysicalDevice phys, VkDevice dev) {
    if (!S.up) return;
    device_calls(dev);
    sl::AdapterInfo ai{};
    ai.vkPhysicalDevice = (void *)phys;
    sl::Result r = slIsFeatureSupported(sl::kFeatureDLSS_G, ai);
    if (r != sl::Result::eOk) {
        rt_log("dlssg: DLSS-G not supported on this GPU or system (%s; it needs an RTX 40 or newer, a current driver and "
               "hardware-accelerated GPU scheduling on): off", res_name(r));
        return;
    }
    S.supported = 1;
    sl::FeatureRequirements req{};
    if (slGetFeatureRequirements(sl::kFeatureDLSS_G, req) == sl::Result::eOk)
        rt_log("dlssg: requirements: flags %#x, %u extra graphics and %u extra compute queues, %u instance and %u device "
               "extensions", (unsigned)req.flags, req.vkNumGraphicsQueuesRequired, req.vkNumComputeQueuesRequired,
               req.vkNumInstanceExtensions, req.vkNumDeviceExtensions);
    sl::ReflexOptions reflex{};
    reflex.mode = sl::ReflexMode::eLowLatency;
    // With Vulkan frame generation, a Reflex frame limit can pace every Streamline present, including generated
    // frames. The game's pacer applies dlssg_fps to rendered frames before they reach Streamline instead.
    r = slReflexSetOptions(reflex);
    rt_log("dlssg: Streamline Reflex low latency %s", r == sl::Result::eOk ? "on" : "FAILED");
    rt_log("dlssg: DLSS-G supported; it turns on at the first tagged frame");
}

extern "C" int vk_dlssg_available(void) { return S.up && S.supported; }
extern "C" int vk_dlssg_live(void) { return vk_dlssg_available() && __atomic_load_n(&S.last_tag_frame, __ATOMIC_RELAXED) != 0; }
extern "C" unsigned vk_dlssg_max_multiplier(void) { return __atomic_load_n(&S.max_multiplier, __ATOMIC_RELAXED); }
extern "C" uint64_t vk_dlssg_frame_period_ns(void) { return __atomic_load_n(&S.period_ns, __ATOMIC_RELAXED); }
extern "C" uint64_t vk_dlssg_extra_presented(void) { return __atomic_load_n(&S.extra_shown, __ATOMIC_RELAXED); }
extern "C" int vk_dlssg_generating(void) { return __atomic_load_n(&S.generating, __ATOMIC_RELAXED); }

static sl::FrameToken *token(uint64_t id) {
    sl::FrameToken *t = nullptr;
    uint32_t idx = (uint32_t)id;
    if (slGetNewFrameToken(t, &idx) != sl::Result::eOk) return nullptr;
    return t;
}

extern "C" void vk_dlssg_marker(int marker, uint64_t id) {
    if (!vk_dlssg_available() || !id) return;
    // the port's marker numbers are VkLatencyMarkerNV's: 0-5 match sl::PCLMarker; 6 (input sample) is PCL's 13
    sl::PCLMarker m = marker == 6 ? sl::PCLMarker::eControllerInputSample : (sl::PCLMarker)marker;
    if (marker > 6) return;
    sl::FrameToken *t = token(id);
    if (t) slPCLSetMarker(m, *t);
}

extern "C" void vk_dlssg_sleep(uint64_t id) {
    if (!vk_dlssg_available() || !id) return;
    static PFun_slReflexSleep *sleep_fn;
    if (!sleep_fn) {
        void *f = nullptr;
        if (slGetFeatureFunction(sl::kFeatureReflex, "slReflexSleep", f) != sl::Result::eOk || !f) return;
        sleep_fn = (PFun_slReflexSleep *)f;
    }
    sl::FrameToken *t = token(id);
    if (t) sleep_fn(*t);
}

extern "C" void vk_dlssg_menu(int open) { __atomic_store_n(&S.menu, open, __ATOMIC_RELAXED); }

static void api_error(const sl::APIError &e) {
    static int said;
    if (said++ < 8) rt_log("dlssg: Vulkan error %d in Streamline's present", (int)e.vkRes);
}

extern "C" void vk_dlssg_before_present(uint32_t sc_w, uint32_t sc_h, VkFormat sc_fmt) {
    if (!vk_dlssg_available()) return;
    S.presents++;
    // generation runs while the game's frames are tagged and no menu or fade is up; a present without a tagged
    // frame in the last few (a loading screen, the title before the world) turns it off
    uint64_t last = __atomic_load_n(&S.last_tag_frame, __ATOMIC_RELAXED);
    uint64_t now = vk_reflex_frame();
    int on = last && now - last < 4 && !__atomic_load_n(&S.menu, __ATOMIC_RELAXED);
    unsigned max_multiplier = vk_dlssg_max_multiplier();
    if (cfg_version() != S.ov_ver) {
        S.ov_ver = cfg_version();
        S.ov_on = strcmp(cfg_value("TOTK_PERF_OVERLAY"), "off") != 0;
        if (!S.ov_on) __atomic_store_n(&S.generating, 0, __ATOMIC_RELAXED);
    }
    int periodic = S.presents == 1 || S.presents - S.last_state_present >= (max_multiplier ? 600u : 60u);
    if (periodic || S.ov_on) {
        if (periodic) S.last_state_present = S.presents;
        sl::DLSSGState st{};
        // the state is read here, on the present thread, as Streamline asks: numFramesActuallyPresented is the number of
        // pictures the last game present came out as. With the overlay on it is read every present and the pictures
        // beyond the game's own are counted, so the overlay's rate over a window is the pictures actually shown.
        if (slDLSSGGetState(kViewport, st, nullptr) == sl::Result::eOk) {
            if (S.ov_on) {
                unsigned n = st.numFramesActuallyPresented;
                if (n > 1) __atomic_add_fetch(&S.extra_shown, n - 1, __ATOMIC_RELAXED);
                __atomic_store_n(&S.generating, n > 1, __ATOMIC_RELAXED);
            }
            if (periodic && st.numFramesToGenerateMax) {
                unsigned reported = st.numFramesToGenerateMax + 1;
                if (reported != max_multiplier) {
                    unsigned requested = S.requested_frames + 1;
                    if (reported < requested)
                        rt_log("dlssg: %ux requested, using %ux supported by Streamline", requested, reported);
                    __atomic_store_n(&S.max_multiplier, reported, __ATOMIC_RELAXED);
                    max_multiplier = reported;
                }
            }
            static unsigned said_status = ~0u;
            if (periodic && ((unsigned)st.status != said_status || cfg_bool("TOTK_DLSSG_VERBOSE"))) {
                said_status = (unsigned)st.status;
                rt_log("dlssg: state: status %#x%s%s%s%s, up to %u generated frames, %.0f MB, %u output frames in "
                       "the last game present", (unsigned)st.status,
                       (st.status & sl::DLSSGStatus::eFailResolutionTooLow) ? " (resolution too low)" : "",
                       (st.status & sl::DLSSGStatus::eFailReflexNotDetectedAtRuntime) ? " (Reflex not detected)" : "",
                       (st.status & sl::DLSSGStatus::eFailHDRFormatNotSupported) ? " (HDR format not supported)" : "",
                       (st.status & sl::DLSSGStatus::eFailCommonConstantsInvalid) ? " (constants invalid)" : "",
                       st.numFramesToGenerateMax, st.estimatedVRAMUsageInBytes / 1048576.0, st.numFramesActuallyPresented);
            }
        }
    }
    // Until the capability query succeeds, only request single-frame generation.
    unsigned max_frames = max_multiplier ? max_multiplier - 1 : 1;
    unsigned frames = S.requested_frames < max_frames ? S.requested_frames : max_frames;
    if (on == S.mode_set && frames == S.frames_set && sc_w == S.sc_w && sc_h == S.sc_h && sc_fmt == S.sc_fmt) return;
    sl::DLSSGOptions o{};
    o.mode = on ? sl::DLSSGMode::eOn : sl::DLSSGMode::eOff;
    o.numFramesToGenerate = (uint32_t)frames;
    // the scene's depth and motion are smaller than the back buffer and move with the game's dynamic resolution;
    // keep the resources over menus (eOff) so coming back does not stutter
    o.flags = sl::DLSSGFlags::eDynamicResolutionEnabled | sl::DLSSGFlags::eRetainResourcesWhenOff;
    o.colorWidth = sc_w, o.colorHeight = sc_h;
    o.colorBufferFormat = (uint32_t)sc_fmt;
    o.mvecBufferFormat = VK_FORMAT_R16G16_SFLOAT;
    o.depthBufferFormat = VK_FORMAT_D32_SFLOAT;
    o.onErrorCallback = api_error;
    sl::Result r = slDLSSGSetOptions(kViewport, o);
    if (on != S.mode_set || frames != S.frames_set)
        rt_log("dlssg: frame generation %s (%ux, back buffer %ux%u format %d)%s", on ? "on" : "off", frames + 1, sc_w, sc_h,
               (int)sc_fmt, r == sl::Result::eOk ? "" : " - slDLSSGSetOptions FAILED");
    if (r == sl::Result::eOk) {
        uint64_t period_ns = on && S.fps > 0 ? (1000000000ull * (frames + 1) + S.fps / 2) / S.fps : 0;
        if (period_ns && (on != S.mode_set || frames != S.frames_set))
            rt_log("dlssg: %d fps output target at %ux: game pacer cap %.1f rendered fps", S.fps, frames + 1,
                   (double)S.fps / (frames + 1));
        __atomic_store_n(&S.period_ns, period_ns, __ATOMIC_RELAXED);
    }
    S.mode_set = on, S.frames_set = frames, S.sc_w = sc_w, S.sc_h = sc_h, S.sc_fmt = sc_fmt;
}

// ---------------------------------------------------------------- matrices (doubles: the world is kilometres wide)
static void mat_load(double m[16], const float *rows) {   // 4 rows of 4 floats, game convention (clip = M * v)
    for (int i = 0; i < 16; i++) m[i] = rows[i];
}

// NVN's -w..w clip depth to Vulkan's 0..w: z' = 0.5 z + 0.5 w, so device depth = z' / w as the depth image holds it
static void depth_01(double m[16]) {
    for (int j = 0; j < 4; j++) m[8 + j] = 0.5 * m[8 + j] + 0.5 * m[12 + j];
}

static void mat_mul(double r[16], const double a[16], const double b[16]) {
    double t[16];
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) {
            double s = 0;
            for (int k = 0; k < 4; k++) s += a[i * 4 + k] * b[k * 4 + j];
            t[i * 4 + j] = s;
        }
    memcpy(r, t, sizeof t);
}

static int mat_inv(double r[16], const double m[16]) {
    double a[4][8];
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 8; j++) a[i][j] = j < 4 ? m[i * 4 + j] : (j - 4 == i);
    for (int c = 0; c < 4; c++) {
        int p = c;
        for (int i = c + 1; i < 4; i++)
            if (fabs(a[i][c]) > fabs(a[p][c])) p = i;
        if (fabs(a[p][c]) < 1e-30) return 0;
        if (p != c)
            for (int j = 0; j < 8; j++) {
                double t = a[c][j];
                a[c][j] = a[p][j], a[p][j] = t;
            }
        double d = a[c][c];
        for (int j = 0; j < 8; j++) a[c][j] /= d;
        for (int i = 0; i < 4; i++)
            if (i != c) {
                double f = a[i][c];
                for (int j = 0; j < 8; j++) a[i][j] -= f * a[c][j];
            }
    }
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) r[i * 4 + j] = a[i][j + 4];
    return 1;
}

// Streamline's matrices are row-major for row vectors (v * M): the transpose of the game's (M * v)
static sl::float4x4 to_sl(const double m[16]) {
    sl::float4x4 o;
    for (int i = 0; i < 4; i++)
        o.row[i] = sl::float4((float)m[0 * 4 + i], (float)m[1 * 4 + i], (float)m[2 * 4 + i], (float)m[3 * 4 + i]);
    return o;
}

static sl::Resource image_res(VkImage img, VkImageView view, VkFormat f, uint32_t w, uint32_t h, uint32_t usage) {
    sl::Resource r(sl::ResourceType::eTex2d, (void *)img, nullptr, (void *)view, (uint32_t)VK_IMAGE_LAYOUT_GENERAL);
    r.width = w, r.height = h, r.nativeFormat = (uint32_t)f, r.mipLevels = 1, r.arrayLayers = 1;
    r.flags = 0, r.usage = usage;
    return r;
}

extern "C" int vk_dlssg_tag(VkCommandBuffer cb, uint64_t id, const VkFgScene *s, VkImageView depth_view,
                            VkImageView mv_view, const float *rows, int minus_w, float jx, float jy) {
    if (!vk_dlssg_available() || !id || !rows) return 0;
    sl::FrameToken *t = token(id);
    if (!t) return S.tag_fail++, 0;
    double p[16], vp[16];
    mat_load(p, rows + 7 * 4);
    mat_load(vp, rows + 3 * 4);
    if (minus_w) depth_01(p), depth_01(vp);
    double ip[16], ivp[16];
    if (!mat_inv(ip, p) || !mat_inv(ivp, vp)) return S.tag_fail++, 0;
    sl::Constants c{};
    c.cameraViewToClip = to_sl(p);
    c.clipToCameraView = to_sl(ip);
    // row vectors: clip_prev = clip * clipToPrevClip, with clip = world * VP: clipToPrevClip = VP^-1 * VP_prev, which in
    // the game's convention (column vectors) is VP_prev * VP^-1, transposed
    double c2p[16], p2c[16];
    int reset = s->reset || !S.have_prev;
    if (reset) {
        memcpy(c2p, (const double[16]){1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}, sizeof c2p);
        memcpy(p2c, c2p, sizeof p2c);
    } else {
        mat_mul(c2p, S.prev_vp, ivp);
        if (!mat_inv(p2c, c2p)) memcpy(p2c, (const double[16]){1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}, sizeof p2c);
    }
    memcpy(S.prev_vp, vp, sizeof vp);
    S.have_prev = 1;
    S.cuts += reset;
    c.clipToPrevClip = to_sl(c2p);
    c.prevClipToClip = to_sl(p2c);
    c.clipToLensClip = to_sl((const double[16]){1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1});
    c.jitterOffset = sl::float2(jx, jy);   // DLSS's jitter (render pixels), 0 without DLSS
    c.mvecScale = sl::float2(1.0f / (float)s->w, 1.0f / (float)s->h);   // scene pixels to [-1, 1]
    c.cameraPinholeOffset = sl::float2(0.0f, 0.0f);
    c.cameraPos = sl::float3(s->pos[0], s->pos[1], s->pos[2]);
    c.cameraUp = sl::float3(s->up[0], s->up[1], s->up[2]);
    c.cameraRight = sl::float3(s->right[0], s->right[1], s->right[2]);
    c.cameraFwd = sl::float3(s->fwd[0], s->fwd[1], s->fwd[2]);
    c.cameraNear = s->near_m;
    c.cameraFar = s->infinite || s->far_m <= s->near_m ? 100000.0f : s->far_m;
    c.cameraFOV = s->fov_y;
    c.cameraAspectRatio = (float)s->w / (float)s->h;
    c.depthInverted = s->inverted ? sl::Boolean::eTrue : sl::Boolean::eFalse;
    c.cameraMotionIncluded = sl::Boolean::eTrue;
    c.motionVectors3D = sl::Boolean::eFalse;
    c.reset = reset ? sl::Boolean::eTrue : sl::Boolean::eFalse;
    c.orthographicProjection = sl::Boolean::eFalse;
    c.motionVectorsDilated = sl::Boolean::eFalse;
    c.motionVectorsJittered = sl::Boolean::eFalse;
    if (slSetConstants(c, *t, kViewport) != sl::Result::eOk) return S.tag_fail++, 0;
    const uint32_t zu = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    const uint32_t mu = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    sl::Resource depth = image_res(s->depth, depth_view, VK_FORMAT_D32_SFLOAT, s->w, s->h, zu);
    sl::Resource mv = image_res(s->mv, mv_view, VK_FORMAT_R16G16_SFLOAT, s->w, s->h, mu);
    sl::Extent ext{0, 0, s->w, s->h};
    sl::ResourceTag tags[] = {sl::ResourceTag(&depth, sl::kBufferTypeDepth, sl::ResourceLifecycle::eOnlyValidNow, &ext),
                              sl::ResourceTag(&mv, sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eOnlyValidNow, &ext)};
    sl::Result r = slSetTagForFrame(*t, kViewport, tags, 2, (sl::CommandBuffer *)cb);
    if (r != sl::Result::eOk) {
        if (S.tag_fail++ < 4) rt_log("dlssg: slSetTagForFrame failed (%s)", res_name(r));
        return 0;
    }
    if (!S.tags++)
        rt_log("dlssg: first frame tagged: frame %llu, scene %ux%u, near %g m, far %g m, vertical FOV %.1f degrees, depth %s",
               (unsigned long long)id, s->w, s->h, c.cameraNear, c.cameraFar, s->fov_y * 57.29578f,
               s->inverted ? "inverted" : "standard");
    __atomic_store_n(&S.last_tag_frame, id, __ATOMIC_RELAXED);
    return 1;
}

// ---------------------------------------------------------------- the HUD-less picture
struct HlImg {
    VkImage img;
    VkImageView view;
    VmaAllocation mem;
    uint32_t w, h;
    VkFormat fmt;
};

static struct {
    HlImg cap[2];                  // replay thread: the copies before the HUD, alternating (the present of the frame
                                   // before may still read the other: the replay's next submission waits for its blit)
    uint64_t cap_frame[2];         // the frame each copy holds (0: none), atomics
    int k;
    HlImg srgb, unorm;             // present thread: an 8-bit window texture's picture, sRGB-encoded (and its UNORM twin)
    HlImg bb;                      // present thread: the back buffer's twin
    HlImg alpha[2], alpha_bb;
    uint64_t alpha_frame[2];
    uint64_t alpha_tagged;
    uint64_t captured, tagged, null_tags;
    int any;                       // a HUD-less picture was tagged (from then on a frame without one gets a null tag)
} HL;

static void hl_free(VkCtx *c, HlImg *m) {
    if (m->view) vkDestroyImageView(c->device, m->view, nullptr);
    if (m->img) vmaDestroyImage(c->vma, m->img, m->mem);
    *m = HlImg{};
}

// m at w x h in fmt; another size or format waits for the device first (earlier submissions may still read the old)
static int hl_ensure(VkCtx *c, HlImg *m, uint32_t w, uint32_t h, VkFormat fmt, VkImageUsageFlags usage) {
    if (m->img && m->w == w && m->h == h && m->fmt == fmt) return 1;
    if (m->img) {
        vk_queue_lock();
        vk_sl.DeviceWaitIdle(c->device);
        vk_queue_unlock();
        hl_free(c, m);
    }
    VkImageCreateInfo ii = {};
    ii.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, ii.imageType = VK_IMAGE_TYPE_2D, ii.format = fmt;
    ii.extent = {w, h, 1}, ii.mipLevels = 1, ii.arrayLayers = 1, ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL, ii.usage = usage, ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VmaAllocationCreateInfo ai = {};
    ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    if (vmaCreateImage(c->vma, &ii, &ai, &m->img, &m->mem, nullptr) != VK_SUCCESS) {
        static int said;
        if (!said++) rt_log("dlssg: no memory for a %ux%u HUD-less picture (format %d)", w, h, (int)fmt);
        *m = HlImg{};
        return 0;
    }
    m->w = w, m->h = h, m->fmt = fmt;
    return 1;
}

static void hl_barrier(VkCommandBuffer cb, VkImage img, VkImageLayout from, VkImageLayout to, VkPipelineStageFlags2 ss,
                       VkAccessFlags2 sa, VkPipelineStageFlags2 ds, VkAccessFlags2 da) {
    VkImageMemoryBarrier2 b = {};
    b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    b.srcStageMask = ss, b.srcAccessMask = sa, b.dstStageMask = ds, b.dstAccessMask = da;
    b.oldLayout = from, b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img, b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkDependencyInfo d = {};
    d.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, d.imageMemoryBarrierCount = 1, d.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cb, &d);
}

static const VkPipelineStageFlags2 kAll = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, kXfer = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
static const VkImageUsageFlags kHlUsage =
    VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;

extern "C" int vk_dlssg_hudless_capture(VkCommandBuffer cb, uint64_t id, VkImage src, VkFormat fmt, uint32_t level,
                                        uint32_t layer, uint32_t w, uint32_t h) {
    if (!vk_dlssg_available() || !id || !src) return 0;
    VkCtx *c = vk_ctx();
    int k = HL.k ^ 1;
    HlImg *m = &HL.cap[k];
    if (!(m->img && m->w == w && m->h == h && m->fmt == fmt)) {
        // a new size or format: both copies again, once every queued present (which may read them) was submitted
        vk_present_drain();
        __atomic_store_n(&HL.cap_frame[0], 0, __ATOMIC_RELEASE);
        __atomic_store_n(&HL.cap_frame[1], 0, __ATOMIC_RELEASE);
        if (!hl_ensure(c, &HL.cap[0], w, h, fmt, kHlUsage) || !hl_ensure(c, &HL.cap[1], w, h, fmt, kHlUsage)) return 0;
    }
    __atomic_store_n(&HL.cap_frame[k], 0, __ATOMIC_RELEASE);
    hl_barrier(cb, src, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, kAll, VK_ACCESS_2_MEMORY_WRITE_BIT, kXfer,
               VK_ACCESS_2_TRANSFER_READ_BIT);
    hl_barrier(cb, m->img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, kAll, 0, kXfer,
               VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkImageCopy cp = {};
    cp.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, layer, 1};
    cp.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    cp.extent = {w, h, 1};
    vkCmdCopyImage(cb, src, VK_IMAGE_LAYOUT_GENERAL, m->img, VK_IMAGE_LAYOUT_GENERAL, 1, &cp);
    // the HUD's draws into src wait for the copy's read; the present reads the copy
    hl_barrier(cb, src, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, kXfer, 0, kAll, 0);
    hl_barrier(cb, m->img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, kXfer, VK_ACCESS_2_TRANSFER_WRITE_BIT, kAll,
               VK_ACCESS_2_MEMORY_READ_BIT);
    HL.k = k;
    __atomic_store_n(&HL.cap_frame[k], id, __ATOMIC_RELEASE);
    if (!HL.captured++)
        rt_log("dlssg: first HUD-less picture: frame %llu, %ux%u format %d", (unsigned long long)id, w, h, (int)fmt);
    return 1;
}

extern "C" VkImageView vk_dlssg_ui_alpha_begin(VkCommandBuffer cb, uint64_t id, uint32_t w, uint32_t h) {
    const int k = HL.k;
    if (__atomic_load_n(&HL.cap_frame[k], __ATOMIC_ACQUIRE) != id) return VK_NULL_HANDLE;
    VkCtx *c = vk_ctx();
    constexpr auto fmt = VK_FORMAT_R8_UNORM;
    static int supported = -1;
    if (supported < 0) {
        VkFormatProperties p, out;
        vkGetPhysicalDeviceFormatProperties(c->phys, fmt, &p);
        vkGetPhysicalDeviceFormatProperties(c->phys, VK_FORMAT_R16_SFLOAT, &out);
        const VkFormatFeatureFlags src = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT | VK_FORMAT_FEATURE_BLIT_SRC_BIT |
                                         VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        const VkFormatFeatureFlags dst = VK_FORMAT_FEATURE_BLIT_DST_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
        supported = (p.optimalTilingFeatures & src) == src && (out.optimalTilingFeatures & dst) == dst;
    }
    if (!supported) return VK_NULL_HANDLE;
    HlImg *a = &HL.alpha[k];
    __atomic_store_n(&HL.alpha_frame[k], 0, __ATOMIC_RELEASE);
    if (a->img && (a->w != w || a->h != h)) vk_present_drain();
    if (!hl_ensure(c, a, w, h, fmt, kHlUsage | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)) return VK_NULL_HANDLE;
    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (!a->view) {
        VkImageViewCreateInfo vi{};
        vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vi.image = a->img;
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = fmt;
        vi.subresourceRange = range;
        if (vkCreateImageView(c->device, &vi, nullptr, &a->view) != VK_SUCCESS) return VK_NULL_HANDLE;
    }
    hl_barrier(cb, a->img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, kAll, 0, kXfer, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkClearColorValue zero{};
    vkCmdClearColorImage(cb, a->img, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &range);
    hl_barrier(cb, a->img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, kXfer, VK_ACCESS_2_TRANSFER_WRITE_BIT,
               VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
               VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    return a->view;
}

extern "C" void vk_dlssg_ui_alpha_finish(uint64_t id) {
    if (__atomic_load_n(&HL.cap_frame[HL.k], __ATOMIC_ACQUIRE) == id)
        __atomic_store_n(&HL.alpha_frame[HL.k], id, __ATOMIC_RELEASE);
}

extern "C" void vk_dlssg_ui_alpha_tag(VkCommandBuffer cb, uint64_t id, uint32_t w, uint32_t h, const int rect[4],
                                     const int to[4], uint32_t tw, uint32_t th, int has_hudless) {
    if (!id) return;
    HlImg *src = nullptr;
    for (int k = 0; has_hudless && k < 2; k++) {
        if (__atomic_load_n(&HL.alpha_frame[k], __ATOMIC_ACQUIRE) == id && HL.alpha[k].w == w && HL.alpha[k].h == h)
            src = &HL.alpha[k];
    }
    if (!src && !HL.alpha_tagged) return;
    sl::FrameToken *t = token(id);
    if (!t) return;
    // Streamline's Vulkan format conversion recognizes R16F as a single channel.
    if (!src || !hl_ensure(vk_ctx(), &HL.alpha_bb, tw, th, VK_FORMAT_R16_SFLOAT, kHlUsage)) {
        sl::ResourceTag tag(nullptr, sl::kBufferTypeUIAlpha, sl::ResourceLifecycle::eValidUntilPresent);
        slSetTagForFrame(*t, kViewport, &tag, 1, (sl::CommandBuffer *)cb);
        return;
    }
    VkImage dst = HL.alpha_bb.img;
    hl_barrier(cb, dst, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kAll, 0, kXfer,
               VK_ACCESS_2_TRANSFER_WRITE_BIT);
    if (to[0] || to[1] || (uint32_t)to[2] != tw || (uint32_t)to[3] != th) {
        VkClearColorValue zero{};
        VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &range);
        hl_barrier(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kXfer,
                   VK_ACCESS_2_TRANSFER_WRITE_BIT, kXfer, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    }
    hl_barrier(cb, src->img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
               VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, kXfer, VK_ACCESS_2_TRANSFER_READ_BIT);
    VkImageBlit blit{};
    blit.srcSubresource = blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.srcOffsets[0] = {rect[0], rect[1], 0};
    blit.srcOffsets[1] = {rect[0] + rect[2], rect[1] + rect[3], 1};
    blit.dstOffsets[0] = {to[0], to[1], 0};
    blit.dstOffsets[1] = {to[0] + to[2], to[1] + to[3], 1};
    vkCmdBlitImage(cb, src->img, VK_IMAGE_LAYOUT_GENERAL, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
    hl_barrier(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, kXfer,
               VK_ACCESS_2_TRANSFER_WRITE_BIT, kAll, VK_ACCESS_2_MEMORY_READ_BIT);
    sl::Resource res = image_res(dst, VK_NULL_HANDLE, VK_FORMAT_R16_SFLOAT, tw, th, kHlUsage);
    sl::Extent ext{0, 0, tw, th};
    sl::ResourceTag tag(&res, sl::kBufferTypeUIAlpha, sl::ResourceLifecycle::eOnlyValidNow, &ext);
    sl::Result r = slSetTagForFrame(*t, kViewport, &tag, 1, (sl::CommandBuffer *)cb);
    if (r == sl::Result::eOk) {
        if (!HL.alpha_tagged++)
            rt_log("dlssg: first UI alpha tagged: frame %llu, %ux%u", (unsigned long long)id, tw, th);
        else if (HL.alpha_tagged % 600 == 0 && cfg_bool("TOTK_DLSSG_VERBOSE"))
            rt_log("dlssg: %llu frames with UI alpha tagged", (unsigned long long)HL.alpha_tagged);
    } else {
        static int said;
        if (!said++) rt_log("dlssg: UI alpha tag failed (%s)", res_name(r));
    }
}

static int is_8bit(VkFormat f) {
    return f == VK_FORMAT_R8G8B8A8_UNORM || f == VK_FORMAT_R8G8B8A8_SRGB || f == VK_FORMAT_B8G8R8A8_UNORM ||
           f == VK_FORMAT_B8G8R8A8_SRGB;
}

extern "C" int vk_dlssg_hudless_source(VkCommandBuffer cb, uint64_t id, VkFormat fmt, uint32_t w, uint32_t h,
                                       VkImage *img) {
    *img = VK_NULL_HANDLE;
    if (!vk_dlssg_available() || !id) return 0;
    int k = -1;
    for (int i = 0; i < 2; i++)
        if (__atomic_load_n(&HL.cap_frame[i], __ATOMIC_ACQUIRE) == id) k = i;
    if (k < 0) return 0;
    const HlImg *m = &HL.cap[k];
    if (m->w != w || m->h != h) return 0;
    if (m->fmt == fmt) return *img = m->img, 1;   // the float picture (HDR10's present reads the game's float picture)
    if (!is_8bit(fmt) || is_8bit(m->fmt)) return 0;
    // the 8-bit window texture: the game's last copy sRGB-encodes the float picture into it. The blit into an sRGB
    // image encodes the same way; a UNORM window texture holds those codes as they are (a copy of the bytes).
    VkCtx *c = vk_ctx();
    int bgra = fmt == VK_FORMAT_B8G8R8A8_UNORM || fmt == VK_FORMAT_B8G8R8A8_SRGB;
    VkFormat sf = bgra ? VK_FORMAT_B8G8R8A8_SRGB : VK_FORMAT_R8G8B8A8_SRGB;
    if (!hl_ensure(c, &HL.srgb, w, h, sf, kHlUsage)) return 0;
    hl_barrier(cb, HL.srgb.img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, kAll, 0, kXfer,
               VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkImageBlit b = {};
    b.srcSubresource = b.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    b.srcOffsets[1] = b.dstOffsets[1] = {(int32_t)w, (int32_t)h, 1};
    vkCmdBlitImage(cb, m->img, VK_IMAGE_LAYOUT_GENERAL, HL.srgb.img, VK_IMAGE_LAYOUT_GENERAL, 1, &b, VK_FILTER_NEAREST);
    hl_barrier(cb, HL.srgb.img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, kXfer, VK_ACCESS_2_TRANSFER_WRITE_BIT,
               kAll, VK_ACCESS_2_MEMORY_READ_BIT);
    if (fmt == sf) return *img = HL.srgb.img, 1;
    if (!hl_ensure(c, &HL.unorm, w, h, fmt, kHlUsage)) return 0;
    hl_barrier(cb, HL.unorm.img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, kAll, 0, kXfer,
               VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkImageCopy cp = {};
    cp.srcSubresource = cp.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    cp.extent = {w, h, 1};
    vkCmdCopyImage(cb, HL.srgb.img, VK_IMAGE_LAYOUT_GENERAL, HL.unorm.img, VK_IMAGE_LAYOUT_GENERAL, 1, &cp);
    hl_barrier(cb, HL.unorm.img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, kXfer, VK_ACCESS_2_TRANSFER_WRITE_BIT,
               kAll, VK_ACCESS_2_MEMORY_READ_BIT);
    return *img = HL.unorm.img, 1;
}

extern "C" VkImage vk_dlssg_hudless_target(VkCommandBuffer cb, uint32_t w, uint32_t h, VkFormat fmt) {
    if (!vk_dlssg_available() || !hl_ensure(vk_ctx(), &HL.bb, w, h, fmt, kHlUsage)) return VK_NULL_HANDLE;
    // the last frame's copy by Streamline is done before this frame writes it
    hl_barrier(cb, HL.bb.img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kAll, 0, kXfer,
               VK_ACCESS_2_TRANSFER_WRITE_BIT);
    return HL.bb.img;
}

extern "C" void vk_dlssg_hudless_tag(VkCommandBuffer cb, uint64_t id, VkImage target) {
    if (!vk_dlssg_available() || !id) return;
    if (!target && !HL.any) return;   // never tagged: nothing older to clear
    sl::FrameToken *t = token(id);
    if (!t) return;
    sl::Result r;
    if (target) {
        hl_barrier(cb, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, kXfer,
                   VK_ACCESS_2_TRANSFER_WRITE_BIT, kAll, VK_ACCESS_2_MEMORY_READ_BIT);
        sl::Resource res = image_res(target, VK_NULL_HANDLE, HL.bb.fmt, HL.bb.w, HL.bb.h, kHlUsage);
        sl::Extent ext{0, 0, HL.bb.w, HL.bb.h};
        sl::ResourceTag tag(&res, sl::kBufferTypeHUDLessColor, sl::ResourceLifecycle::eOnlyValidNow, &ext);
        r = slSetTagForFrame(*t, kViewport, &tag, 1, (sl::CommandBuffer *)cb);
        if (r == sl::Result::eOk) {
            if (!HL.tagged++)
                rt_log("dlssg: first HUD-less picture tagged: frame %llu, %ux%u format %d", (unsigned long long)id,
                       HL.bb.w, HL.bb.h, (int)HL.bb.fmt);
            HL.any = 1;
        }
    } else {
        sl::ResourceTag tag(nullptr, sl::kBufferTypeHUDLessColor, sl::ResourceLifecycle::eValidUntilPresent);
        r = slSetTagForFrame(*t, kViewport, &tag, 1, (sl::CommandBuffer *)cb);
        HL.null_tags++;
    }
    if (r != sl::Result::eOk) {
        static int said;
        if (said++ < 4) rt_log("dlssg: the HUD-less tag failed (%s)", res_name(r));
    }
}

extern "C" void vk_dlssg_frame(void) {
    if (!vk_dlssg_available()) return;
    if (S.tags >= S.logged_tags + 3000) {
        S.logged_tags = S.tags;
        rt_log("dlssg: %llu frames tagged (%llu without history), %llu tag failures; HUD-less: %llu copied, %llu "
               "tagged, %llu presents without one", (unsigned long long)S.tags, (unsigned long long)S.cuts,
               (unsigned long long)S.tag_fail, (unsigned long long)HL.captured, (unsigned long long)HL.tagged,
               (unsigned long long)HL.null_tags);
    }
}

extern "C" void vk_dlssg_shutdown(void) {
    if (!S.up) return;
    rt_log("dlssg: over the run %llu frames tagged (%llu without history), %llu tag failures", (unsigned long long)S.tags,
           (unsigned long long)S.cuts, (unsigned long long)S.tag_fail);
    VkCtx *c = vk_ctx();
    if (c) {   // the device is idle (vk_device.c destroy_all)
        for (int i = 0; i < 2; i++) hl_free(c, &HL.cap[i]), HL.cap_frame[i] = 0;
        hl_free(c, &HL.srgb), hl_free(c, &HL.unorm), hl_free(c, &HL.bb);
        hl_free(c, &HL.alpha[0]), hl_free(c, &HL.alpha[1]), hl_free(c, &HL.alpha_bb);
    }
    slShutdown();
    S.up = S.supported = 0;
}

extern "C" __declspec(dllimport) void *__stdcall GetCurrentProcess(void);
extern "C" __declspec(dllimport) int __stdcall TerminateProcess(void *process, unsigned code);

extern "C" void vk_dlssg_exit(int code) {
    if (!S.up) return;
    rt_log("dlssg: exiting without unloading Streamline");
    fflush(stdout);
    fflush(stderr);
    TerminateProcess(GetCurrentProcess(), (unsigned)code);
}

#else   // Streamline is Windows-only: frame_gen = dlssg does nothing elsewhere

extern "C" int vk_dlssg_preinit(void) {
    if (vk_dlssg_wanted()) rt_log("dlssg: NVIDIA DLSS frame generation runs on Windows only: off"), g_wanted = 0;
    return 0;
}
extern "C" void vk_dlssg_instance_ready(VkInstance inst) { (void)inst; }
extern "C" void vk_dlssg_device_ready(VkPhysicalDevice phys, VkDevice dev) { (void)phys, (void)dev; }
extern "C" int vk_dlssg_available(void) { return 0; }
extern "C" int vk_dlssg_live(void) { return 0; }
extern "C" unsigned vk_dlssg_max_multiplier(void) { return 0; }
extern "C" uint64_t vk_dlssg_frame_period_ns(void) { return 0; }
extern "C" uint64_t vk_dlssg_extra_presented(void) { return 0; }
extern "C" int vk_dlssg_generating(void) { return 0; }
extern "C" void vk_dlssg_marker(int marker, uint64_t frame_id) { (void)marker, (void)frame_id; }
extern "C" void vk_dlssg_sleep(uint64_t frame_id) { (void)frame_id; }
extern "C" void vk_dlssg_before_present(uint32_t sc_w, uint32_t sc_h, VkFormat sc_fmt) {
    (void)sc_w, (void)sc_h, (void)sc_fmt;
}
extern "C" void vk_dlssg_menu(int open) { (void)open; }
extern "C" int vk_dlssg_tag(VkCommandBuffer cb, uint64_t frame_id, const VkFgScene *s, VkImageView depth_view,
                            VkImageView mv_view, const float *rows, int minus_w, float jitter_x, float jitter_y) {
    (void)cb, (void)frame_id, (void)s, (void)depth_view, (void)mv_view, (void)rows, (void)minus_w, (void)jitter_x,
        (void)jitter_y;
    return 0;
}
extern "C" int vk_dlssg_hudless_capture(VkCommandBuffer cb, uint64_t frame_id, VkImage src, VkFormat fmt, uint32_t level,
                                        uint32_t layer, uint32_t w, uint32_t h) {
    (void)cb, (void)frame_id, (void)src, (void)fmt, (void)level, (void)layer, (void)w, (void)h;
    return 0;
}
extern "C" int vk_dlssg_hudless_source(VkCommandBuffer cb, uint64_t frame_id, VkFormat fmt, uint32_t w, uint32_t h,
                                       VkImage *img) {
    (void)cb, (void)frame_id, (void)fmt, (void)w, (void)h;
    *img = VK_NULL_HANDLE;
    return 0;
}
extern "C" VkImage vk_dlssg_hudless_target(VkCommandBuffer cb, uint32_t w, uint32_t h, VkFormat fmt) {
    (void)cb, (void)w, (void)h, (void)fmt;
    return VK_NULL_HANDLE;
}
extern "C" void vk_dlssg_hudless_tag(VkCommandBuffer cb, uint64_t frame_id, VkImage target) {
    (void)cb, (void)frame_id, (void)target;
}
extern "C" VkImageView vk_dlssg_ui_alpha_begin(VkCommandBuffer cb, uint64_t id, uint32_t w, uint32_t h) {
    (void)cb, (void)id, (void)w, (void)h;
    return VK_NULL_HANDLE;
}
extern "C" void vk_dlssg_ui_alpha_finish(uint64_t id) { (void)id; }
extern "C" void vk_dlssg_ui_alpha_tag(VkCommandBuffer cb, uint64_t id, uint32_t w, uint32_t h, const int rect[4],
                                     const int to[4], uint32_t tw, uint32_t th, int has_hudless) {
    (void)cb, (void)id, (void)w, (void)h, (void)rect, (void)to, (void)tw, (void)th, (void)has_hudless;
}
extern "C" void vk_dlssg_frame(void) {}
extern "C" void vk_dlssg_shutdown(void) {}
extern "C" void vk_dlssg_exit(int code) { (void)code; }

#endif
